"""Compare complete cold-equip runs from independent game processes."""
import argparse
import json
import math
import re
import statistics
from pathlib import Path


def collect(paths, variant):
    cases = {}
    processes = set()
    builds = set()
    for path in paths:
        report = json.loads(path.read_text(encoding="utf-8-sig"))
        budget_failure = report["outcome"] == "failed" and variant == "candidate" and report.get("underBudget") is False
        if report["variant"] != variant or report.get("measurementComplete") is not True or (
            report["outcome"] != "passed" and not budget_failure
        ):
            raise ValueError(f"{path}: expected a completed {variant} run, got {report['outcome']}")
        case = report["caseName"]
        label = case + " (immediate)" if report.get("immediateRequest") else case
        if variant == "candidate" and report.get("immediateRequest") and (
            report.get("requestBeforeReady") is not True or report.get("readyBeforeSceneStart") is not True
        ):
            raise ValueError(f"{path}: missing evidence that the immediate request waited for this fit")
        process = str(report["processStartFileTime"])
        if not process.isdecimal() or int(process) == 0 or (case, process) in processes:
            raise ValueError(f"{path}: missing or repeated cold process for {case}")
        processes.add((case, process))
        if any(not re.fullmatch(r"[0-9a-fA-F]{64}", report[field]) for field in ("dllSha256", "seedSha256")):
            raise ValueError(f"{path}: invalid DLL or seed hash")
        builds.add(report["dllSha256"].upper())
        profile = report["profile"]
        callback = profile["zones"]["sceneEvent"]
        if profile["frames"] < 1 or callback["calls"] < 1:
            raise ValueError(f"{path}: no completed ticks or scene callbacks")
        worst = profile["worst_ms"]
        callback_max = callback["maximum_ms"]
        if not all(math.isfinite(x) and x >= 0 for x in (worst, callback_max, report["equipToReadyMs"])):
            raise ValueError(f"{path}: invalid frame time, callback maximum or fit latency")
        limit = report["worstBudgetMs"]
        if not math.isfinite(limit) or limit <= 0:
            raise ValueError(f"{path}: invalid cold-equip budget")
        under = max(worst, callback_max) < limit
        if limit == 4 and profile["spikes"] > 0:
            under = False
        if variant == "candidate" and report.get("transitionFailures"):
            under = False
        if report["underBudget"] != under:
            raise ValueError(f"{path}: reported verdict disagrees with the native measurements")
        identity = {k: report[k] for k in ("plugin", "localFormId", "ground", "worn", "fitId", "seedSha256", "worstBudgetMs")}
        if "helmetAssets" in report:
            identity["helmetAssets"] = sorted(report["helmetAssets"], key=lambda asset: asset["file"].lower())
        entry = cases.setdefault(label, {"fixture": identity, "runs": []})
        if entry["fixture"] != identity:
            raise ValueError(f"{path}: changed asset, save, fit or budget within {case}")
        entry["runs"].append({"report": str(path.resolve()), "process_start": process, "frames": profile["frames"],
                              "worst_tick_ms": worst, "worst_callback_ms": callback_max,
                              "p99_tick_upper_ms": profile["p99_ms"], "equip_to_ready_ms": report["equipToReadyMs"],
                              "worker_ms": report.get("workerMs"), "spikes": profile["spikes"],
                              "request_before_ready": report.get("requestBeforeReady"),
                              "ready_before_scene_start": report.get("readyBeforeSceneStart"),
                              "native_timing": report.get("nativeTiming"),
                              "under_budget": under})
    if len(builds) != 1:
        raise ValueError(f"Expected exactly one {variant} DLL, got {len(builds)}")
    return cases, builds.pop(), {process for _, process in processes}


def compare(before_paths, after_paths):
    before, baseline_dll, baseline_processes = collect(before_paths, "baseline")
    after, candidate_dll, candidate_processes = collect(after_paths, "candidate")
    if baseline_dll == candidate_dll or baseline_processes & candidate_processes:
        raise ValueError("Before and after must use distinct DLLs and game processes")
    if before.keys() != after.keys():
        raise ValueError("Baseline and candidate helmet cases differ")
    result = {"baseline_dll_sha256": baseline_dll, "candidate_dll_sha256": candidate_dll, "cases": {}, "passed": True}
    for name in sorted(before):
        old, new = before[name], after[name]
        if old["fixture"] != new["fixture"] or len(old["runs"]) != len(new["runs"]):
            raise ValueError(f"{name}: unmatched fixtures or run counts")
        row = {"fixture": old["fixture"]}
        for key, entry in (("baseline", old), ("candidate", new)):
            runs = entry["runs"]
            worst = [r["worst_tick_ms"] for r in runs]
            row[key] = {"max_tick_ms": max(worst), "median_run_max_tick_ms": statistics.median(worst),
                        "median_equip_to_ready_ms": statistics.median(r["equip_to_ready_ms"] for r in runs),
                        "max_callback_ms": max(r["worst_callback_ms"] for r in runs), "runs": runs}
        row["max_tick_reduction_ms"] = round(row["baseline"]["max_tick_ms"] - row["candidate"]["max_tick_ms"], 6)
        row["passed"] = all(r["under_budget"] for r in new["runs"])
        result["passed"] &= row["passed"]
        result["cases"][name] = row
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before", type=Path, nargs="+", required=True)
    parser.add_argument("--after", type=Path, nargs="+", required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        comparison = compare(args.before, args.after)
        args.output.write_text(json.dumps(comparison, indent=2) + "\n", encoding="utf-8")
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.exit(2, f"Cannot compare cold equips: {error}\n")
    for name, row in comparison["cases"].items():
        print(f"{name}: worst tick {row['baseline']['max_tick_ms']:.3f} -> {row['candidate']['max_tick_ms']:.3f} ms")
    raise SystemExit(int(not comparison["passed"]))
