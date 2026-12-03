"""Summarize retained Run-Performance windows without adding nested timings."""
import argparse
import json
import re
from pathlib import Path


def summarize(path):
    report = json.loads(path.read_text(encoding="utf-8-sig"))
    rows = []
    for window in report["windows"]:
        text = window["perf"]
        match = re.search(r"frames (\d+), mod time total ([\d.]+) ms, avg ([\d.]+) ms, spikes\(>=[\d.]+ ms\) (\d+)", text)
        if not match:
            raise ValueError(f"Missing tick summary: {path}: {window['name']}")
        zones = {m[0]: dict(calls=int(m[1]), total_ms=float(m[2]), average_ms=float(m[3]), maximum_ms=float(m[4]))
                 for m in re.findall(r"zone (\w+): calls (\d+), total ([\d.]+) ms, avg ([\d.]+) ms, max ([\d.]+) ms", text)}
        latencies = {m[0]: dict(samples=int(m[1]), p50_upper_ms=float(m[2]), p95_upper_ms=float(m[3]), p99_upper_ms=float(m[4]), overflow=int(m[5]))
                     for m in re.findall(r"test latency (\w+): samples (\d+), p50<=([\d.]+) ms, p95<=([\d.]+) ms, p99<=([\d.]+) ms, overflow (\d+)", text)}
        counts = re.search(r"test counts: scan references (\d+), base acquisitions (\d+), max references/scan (\d+), commands drained (\d+), max commands/drain (\d+)", text)
        sampling = re.search(r"helmet policy reads (?P<helmet_policy_reads>\d+), follower roster reads (?P<follower_roster_reads>\d+), "
                             r"follower change notifications (?P<follower_change_notifications>\d+)", text)
        before = {t["id"]: t["cpuMs"] for t in window.get("threadsBefore", [])}
        threads = sorted([dict(id=t["id"], cpu_ms=t["cpuMs"] - before[t["id"]]) for t in window.get("threadsAfter", []) if t["id"] in before], key=lambda t: -t["cpu_ms"])
        io = {key: int(window["ioAfter"][key]) - int(window["ioBefore"][key]) for key in window.get("ioBefore", {})}
        rows.append(dict(label=report["label"], window=window["name"], frames=int(match[1]), total_ms=float(match[2]),
                         average_ms=float(match[3]), spikes=int(match[4]), zones=zones, latency=latencies,
                         scan_counts=list(map(int, counts.groups())) if counts else None,
                         sampling_counts={name: int(value) for name, value in sampling.groupdict().items()} if sampling else None,
                         process_cpu_ms=window["processCpuMs"], wall_ms=window["elapsedMs"], threads=threads, process_io=io,
                         scene_starts=window.get("sceneStarts"), report=str(path.resolve())))
    return rows


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reports", type=Path, nargs="+")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    rows = [row for path in args.reports for row in summarize(path)]
    args.output.write_text(json.dumps(rows, indent=2) + "\n", encoding="utf-8")
    print("label | window | ticks | mean tick ms | departure mean/max ms | scene starts")
    for row in rows:
        scan = row["zones"].get("departureScan", {})
        print(f"{row['label']} | {row['window']} | {row['frames']} | {row['average_ms']:.4f} | "
              f"{scan.get('average_ms', 0):.4f}/{scan.get('maximum_ms', 0):.3f} | {row['scene_starts']}")
