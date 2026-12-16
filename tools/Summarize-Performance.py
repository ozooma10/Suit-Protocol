"""Summarize retained Run-Performance windows without adding nested timings."""
import argparse
import json
import math
import re
from pathlib import Path


def summarize(path, report=None):
    if report is None:
        report = json.loads(path.read_text(encoding="utf-8-sig"))
    rows = []
    for window in report["windows"]:
        text = window["perf"]
        match = re.search(r"frames (\d+), mod time total ([\d.]+) ms, avg ([\d.]+) ms, spikes\(>=[\d.]+ ms\) (\d+)", text)
        if not match:
            raise ValueError(f"Missing tick summary: {path}: {window['name']}")
        distribution = re.search(r"tick distribution: p50<=([\d.]+) ms, p95<=([\d.]+) ms, p99<=([\d.]+) ms", text)
        worst = re.search(r"worst frame: total ([\d.]+) ms", text)
        zones = {m[0]: dict(calls=int(m[1]), total_ms=float(m[2]), average_ms=float(m[3]), maximum_ms=float(m[4]))
                 for m in re.findall(r"zone (\w+): calls (\d+), total ([\d.]+) ms, avg ([\d.]+) ms, max ([\d.]+) ms", text)}
        latencies = {m[0]: dict(samples=int(m[1]), p50_upper_ms=float(m[2]), p95_upper_ms=float(m[3]), p99_upper_ms=float(m[4]), overflow=int(m[5]))
                     for m in re.findall(r"test latency (\w+): samples (\d+), p50<=([\d.]+) ms, p95<=([\d.]+) ms, p99<=([\d.]+) ms, overflow (\d+)", text)}
        counts = re.search(r"test counts: commands drained (\d+), max commands/drain (\d+)", text)
        sampling = re.search(r"helmet policy reads (?P<helmet_policy_reads>\d+), follower roster reads (?P<follower_roster_reads>\d+)"
                             r"(?:, follower change notifications (?P<follower_change_notifications>\d+))?", text)
        before = {t["id"]: t["cpuMs"] for t in window.get("threadsBefore", [])}
        threads = sorted([dict(id=t["id"], cpu_ms=t["cpuMs"] - before[t["id"]]) for t in window.get("threadsAfter", []) if t["id"] in before], key=lambda t: -t["cpu_ms"])
        io = {key: int(window["ioAfter"][key]) - int(window["ioBefore"][key]) for key in window.get("ioBefore", {})}
        rows.append(dict(label=report["label"], window=window["name"], frames=int(match[1]), total_ms=float(match[2]),
                         average_ms=float(match[3]), spikes=int(match[4]), zones=zones, latency=latencies,
                         p50_ms=float(distribution[1]) if distribution else None, p95_ms=float(distribution[2]) if distribution else None,
                         p99_ms=float(distribution[3]) if distribution else None, worst_ms=float(worst[1]) if worst else None,
                         command_counts=list(map(int, counts.groups())) if counts else None,
                         sampling_counts={name: int(value) for name, value in sampling.groupdict().items() if value is not None} if sampling else None,
                         process_cpu_ms=window.get("processCpuMs"), wall_ms=window.get("elapsedMs"), threads=threads, process_io=io,
                         scene_starts=window.get("sceneStarts"), report=str(path.resolve())))
    return rows


def expected_routes(window):
    route = "suitprotocol.route.helmet."
    equip = {route + "stowed_to_head", route + "stowed_to_head.heller"}
    automatic_remove = {route + "head_to_stowed", route + "head_to_stowed.constellation"}
    manual_remove = {route + "head_to_held", route + "head_to_held.constellation"}
    if window == "cold-arrival":
        return {"00000014": [automatic_remove], "00005986": [automatic_remove]}
    if window.startswith("warm-cycle-"):
        return {"00000014": [equip, manual_remove], "00005986": [equip, automatic_remove]}
    if window == "first-person-cycle":
        return {"00000014": [{"suitprotocol.helmet_1p_equip"}, {"suitprotocol.helmet_1p_remove"}],
                "00005986": [equip, automatic_remove]}
    return {}


def check_window(row, text, limits, category, required_zones):
    name = row["window"]
    failures = []
    minimum = limits["min_frames"]
    if type(minimum) is not int or minimum < 1:
        raise ValueError("live.min_frames must be a positive integer")
    if len(re.findall(r"frames \d+, mod time total", text)) != 1:
        failures.append(f"{name}: ambiguous tick dump")
    if row["frames"] < minimum:
        failures.append(f"{name}: {row['frames']} frames, minimum {minimum}")
    for key, measured in (("mean_ms", row["average_ms"]), ("p99_ms", row["p99_ms"]), ("worst_ms", row["worst_ms"])):
        limit = limits[category][key]
        if type(limit) not in (int, float) or not math.isfinite(limit) or limit <= 0:
            raise ValueError(f"Invalid live budget for {key}: {limit}")
        if measured is None or not math.isfinite(measured) or measured > limit:
            failures.append(f"{name}: {key} {measured}, limit {limit}")
    missing = sorted(zone for zone in required_zones if not row["zones"].get(zone, {}).get("calls"))
    if missing:
        failures.append(f"{name}: missing timing zones {', '.join(missing)}")
    # Scene callbacks can also run between ticks. Gate their longest call
    # independently, without adding inclusive timings to the tick total.
    callback = row["zones"].get("sceneEvent")
    if callback and callback["maximum_ms"] > limits[category]["worst_ms"]:
        failures.append(f"{name}: sceneEvent max {callback['maximum_ms']} ms exceeds {limits[category]['worst_ms']} ms")
    startup = row["zones"].get("initializeRuntime")
    if startup:
        limit = limits["initialize_runtime_ms"]
        if type(limit) not in (int, float) or not math.isfinite(limit) or limit <= 0:
            raise ValueError("Invalid initialize_runtime_ms budget")
        if startup["maximum_ms"] > limit:
            failures.append(f"{name}: initializeRuntime max {startup['maximum_ms']} ms exceeds {limit} ms")
    return failures


def check_budgets(report, rows, limits):
    cycles = report.get("cycles")
    if type(cycles) is not int or cycles < 1 or cycles > 100:
        raise ValueError("cycles must specify 1 to 100 warm cycles")
    steady = {"exterior-idle", "exterior-companion", "interior-stowed", "cydonia-idle"}
    required = steady | {"cold-arrival", "cydonia-arrival", *(f"warm-cycle-{n + 1}" for n in range(cycles))}
    if report.get("firstPerson"):
        required.add("first-person-cycle")
    phases = {"environment", "drainCommands", "proxyMaintenance", "availabilityCheck", "policyObservation",
              "protocolTick", "hairMaintenance", "companionTick"}
    failures = []
    seen = set()
    for window, row in zip(report["windows"], rows, strict=True):
        name = row["window"]
        if name not in required or name in seen:
            failures.append(f"{name}: unexpected or duplicate window")
        seen.add(name)
        needed = phases.copy()
        routes = expected_routes(name)
        if routes:
            needed.update(("sceneStart", "sceneEvent"))
        if name == "first-person-cycle":
            needed.add("firstPersonFade")
        failures.extend(check_window(row, window["perf"], limits, "steady" if name in steady else "transition", needed))
        # Zone timings are inclusive, and scene callbacks can also occur outside Tick.
        # A total tick budget applies to the host-measured tick itself.
        if "sceneEvidence" not in window:
            failures.append(f"{name}: missing scene evidence")
            continue
        if len(window["sceneEvidence"]) != window.get("sceneStarts"):
            failures.append(f"{name}: inconsistent scene count")
        actual = {}
        for scene in window["sceneEvidence"]:
            if not re.fullmatch(r"0x[\da-fA-F]+", scene["handle"]) or int(scene["handle"], 16) == 0:
                failures.append(f"{name}: scene {scene['route']} has invalid handle {scene['handle']}")
            actual.setdefault(scene["actor"], []).append(scene["route"])
        if actual.keys() != routes.keys() or any(
            len(actual[actor]) != len(expected) or any(value not in choices for value, choices in zip(actual[actor], expected))
            for actor, expected in routes.items() if actor in actual
        ):
            failures.append(f"{name}: unexpected actor/route sequence {actual}")
    failures.extend(f"missing window {name}" for name in sorted(required - seen))
    if report.get("outcome") != "passed-measurement":
        failures.append(f"measurement outcome {report.get('outcome')}: {report.get('error', 'incomplete')}")
    return failures


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reports", type=Path, nargs="+")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--budgets", type=Path, help="Enforce the live section of this budget file")
    parser.add_argument("--window", choices=("steady", "transition"), help="Check one scoped native dump per input log")
    parser.add_argument("--require-zone", action="append", default=[], help="Require calls to this zone in a scoped dump")
    args = parser.parse_args()
    if args.window and not args.budgets:
        parser.error("--window requires --budgets")
    if args.require_zone and not args.window:
        parser.error("--require-zone requires --window")
    limits = json.loads(args.budgets.read_text(encoding="utf-8-sig"))["live"] if args.budgets else None
    rows = []
    failures = []
    for path in args.reports:
        try:
            if args.window:
                text = path.read_text(encoding="utf-8-sig")
                report = {"label": path.stem, "windows": [{"name": path.stem, "perf": text}]}
                row, = summarize(path, report)
                rows.append(row)
                failures.extend(check_window(row, text, limits, args.window, args.require_zone))
                continue
            report = json.loads(path.read_text(encoding="utf-8-sig"))
            samples = summarize(path, report)
            rows.extend(samples)
            if limits is not None:
                failures.extend(f"{path.name}: {error}" for error in check_budgets(report, samples, limits))
        except (KeyError, ValueError, TypeError) as error:
            failures.append(f"{path}: {error}")
    args.output.write_text(json.dumps(rows, indent=2) + "\n", encoding="utf-8")
    print("label | window | ticks | mean tick ms | scene starts")
    for row in rows:
        print(f"{row['label']} | {row['window']} | {row['frames']} | {row['average_ms']:.4f} | {row['scene_starts']}")
    for failure in failures:
        print(f"FAIL {failure}")
    raise SystemExit(int(bool(failures)))
