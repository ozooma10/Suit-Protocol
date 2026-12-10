"""Unified performance audit, comparison, and interactive HTML dashboard for Suit Protocol.

Reads:
  1. Offline benchmark reports from `suit-protocol-bench` (schema 1 & 2)
  2. Live in-game deep profiler dumps (`*.stats.json` from `--profiling=y`)
  3. Extracted helmet asset benchmark reports (`--helmet-asset`)
  4. Directories containing `*.stats.json` (selects newest capture)

Supports sorting, filtering, automated optimization hotspot detection,
before/after baseline comparison (`--compare`), and self-contained HTML output (`--html`).
"""
from __future__ import annotations

import argparse
import html
import json
import math
import sys
from pathlib import Path
from typing import Any

FRAME_60HZ_US = 16666.6666667


def resolve_input(path: Path) -> Path:
    if path.is_dir():
        candidates = sorted(path.glob("*.stats.json"), key=lambda p: p.stat().st_mtime, reverse=True)
        if not candidates:
            raise FileNotFoundError(f"No *.stats.json files found in {path}")
        return candidates[0]
    if not path.is_file():
        raise FileNotFoundError(f"Profile report not found: {path}")
    return path


def load_json(path: Path) -> dict[str, Any]:
    return json.loads(path.read_text(encoding="utf-8-sig"))


def detect_kind(doc: dict[str, Any]) -> str:
    kind = doc.get("kind")
    if kind in ("suit-protocol-offline-bench", "suit-protocol-live-profile"):
        return kind
    if "workloads" in doc:
        return "suit-protocol-offline-bench"
    if "scopes" in doc and "frames" in doc:
        return "suit-protocol-live-profile"
    if "repeat_in_memory_ms" in doc:
        return "suit-protocol-helmet-asset"
    raise ValueError("Unrecognized profile report format")


def normalize_offline(doc: dict[str, Any], source: Path) -> dict[str, Any]:
    rows = []
    for w in doc.get("workloads", []):
        p50 = float(w.get("median_us", 0.0))
        mean = float(w.get("mean_us", p50))
        p95 = float(w.get("p95_us", 0.0))
        p99 = float(w.get("p99_us", p95))
        mx = float(w.get("max_us", p95))
        mn = float(w.get("min_us", p50))
        allocs = float(w.get("allocs_per_op", 0.0))
        alloc_bytes = float(w.get("alloc_bytes_per_op", 0.0))
        budget = w.get("budget_us")
        tier = str(w.get("tier", "unknown"))
        rows.append({
            "name": str(w["workload"]),
            "category": str(w.get("category", "core")),
            "tier": tier,
            "kind": "workload",
            "description": str(w.get("description", "")),
            "site": "",
            "count": int(w.get("operations_per_sample", 1)) * int(w.get("samples", 1)),
            "calls_per_frame": 1.0 if tier.startswith("per_frame") else 0.0,
            "min_us": mn,
            "p50_us": p50,
            "mean_us": mean,
            "self_mean_us": mean,
            "p95_us": p95,
            "p99_us": p99,
            "max_us": mx,
            "stddev_us": float(w.get("stddev_us", 0.0)),
            "total_ms": p95 / 1000.0,
            "self_total_ms": p95 / 1000.0,
            "ops_per_sec": float(w.get("ops_per_sec", 1e6 / mean if mean > 0 else 0.0)),
            "frame_60hz_pct": float(w.get("frame_60hz_pct", 100.0 * p95 / FRAME_60HZ_US)),
            "allocs_per_op": allocs,
            "self_allocs_per_op": allocs,
            "alloc_bytes_per_op": alloc_bytes,
            "self_alloc_bytes_per_op": alloc_bytes,
            "total_self_allocs": allocs,
            "jitter_ratio": (mx / p50) if p50 > 1e-6 else 1.0,
            "budget_us": float(budget) if budget is not None else None,
            "passed": bool(w.get("passed", True)),
            "threads": [],
        })
    return {
        "kind": "suit-protocol-offline-bench",
        "source": str(source.resolve()),
        "meta": {
            "passed": bool(doc.get("passed", True)),
            "budgets": doc.get("budgets"),
            "filtered": bool(doc.get("filtered", False)),
            "workload_count": len(rows),
        },
        "frames": None,
        "threads": [],
        "counters": [],
        "warnings": [],
        "rows": rows,
    }


def normalize_live(doc: dict[str, Any], source: Path) -> dict[str, Any]:
    frames = doc.get("frames", {})
    timed_frames = max(int(frames.get("count", 0)), 0)
    rows = []
    for s in doc.get("scopes", []):
        count = max(int(s.get("count", 0)), 1)
        total_ns = float(s.get("totalNs", 0.0))
        self_total_ns = float(s.get("selfTotalNs", total_ns))
        mean_us = float(s.get("meanNs", total_ns / count)) / 1000.0
        self_mean_us = float(s.get("selfMeanNs", self_total_ns / count)) / 1000.0
        min_us = float(s.get("minNs", 0.0)) / 1000.0
        p50_us = float(s.get("p50Ns", mean_us * 1000.0)) / 1000.0
        p95_us = float(s.get("p95Ns", mean_us * 1000.0)) / 1000.0
        p99_us = float(s.get("p99Ns", p95_us * 1000.0)) / 1000.0
        max_us = float(s.get("maxNs", 0.0)) / 1000.0
        cpf = float(s.get("callsPerFrame", (count / timed_frames) if timed_frames else 0.0))
        allocs_per_call = float(s.get("allocsPerCall", 0.0))
        self_allocs = int(s.get("selfAllocs", s.get("allocs", 0)))
        self_alloc_bytes = int(s.get("selfAllocBytes", s.get("allocBytes", 0)))
        self_allocs_per_call = float(s.get("selfAllocsPerCall", self_allocs / count))
        alloc_bytes_per_call = float(s.get("allocBytes", 0)) / count
        self_alloc_bytes_per_call = float(self_alloc_bytes) / count
        per_frame_self_us = self_mean_us * cpf if timed_frames else self_mean_us
        rows.append({
            "name": str(s["name"]),
            "category": str(s.get("category", "other")),
            "tier": "lock_wait" if s.get("kind") == "wait" else ("per_frame_live" if cpf >= 0.5 else "event_live"),
            "kind": str(s.get("kind", "scope")),
            "description": str(s.get("site", "")),
            "site": str(s.get("site", "")),
            "count": count,
            "calls_per_frame": cpf,
            "min_us": min_us,
            "p50_us": p50_us,
            "mean_us": mean_us,
            "self_mean_us": self_mean_us,
            "p95_us": p95_us,
            "p99_us": p99_us,
            "max_us": max_us,
            "stddev_us": 0.0,
            "total_ms": total_ns / 1e6,
            "self_total_ms": self_total_ns / 1e6,
            "ops_per_sec": (1e6 / mean_us) if mean_us > 0 else 0.0,
            "frame_60hz_pct": 100.0 * per_frame_self_us / FRAME_60HZ_US,
            "allocs_per_op": allocs_per_call,
            "self_allocs_per_op": self_allocs_per_call,
            "alloc_bytes_per_op": alloc_bytes_per_call,
            "self_alloc_bytes_per_op": self_alloc_bytes_per_call,
            "total_self_allocs": self_allocs,
            "jitter_ratio": (max_us / p50_us) if p50_us > 1e-3 else 1.0,
            "budget_us": None,
            "passed": True,
            "threads": list(s.get("threads", [])),
        })
    cap = doc.get("capture", {})
    warnings = []
    if cap.get("ringWrapped"):
        warnings.append("Trace ring wrapped during window; increase ringEvents or dump sooner.")
    if cap.get("tornEvents"):
        warnings.append(f"{cap['tornEvents']} trace events were skipped mid-write.")
    if cap.get("droppedDescs"):
        warnings.append(f"{cap['droppedDescs']} scope descriptors exceeded kMaxDescs.")
    if cap.get("droppedThreads"):
        warnings.append(f"{cap['droppedThreads']} threads exceeded kMaxThreads.")
    return {
        "kind": "suit-protocol-live-profile",
        "source": str(source.resolve()),
        "meta": {
            "plugin": doc.get("plugin", "Suit Protocol"),
            "dllVersion": doc.get("dllVersion", ""),
            "buildId": doc.get("buildId", ""),
            "gameVersion": doc.get("gameVersion", ""),
            "label": doc.get("label", ""),
            "mode": doc.get("mode", ""),
            "reason": cap.get("reason", ""),
            "startedAt": cap.get("startedAt", ""),
            "durationMs": float(cap.get("durationMs", 0.0)),
            "passed": True,
        },
        "frames": frames,
        "threads": doc.get("threads", []),
        "counters": doc.get("counters", []),
        "warnings": warnings,
        "rows": rows,
    }


def normalize_helmet_asset(doc: dict[str, Any], source: Path) -> dict[str, Any]:
    rows = []
    first = doc.get("first_loose_read_ms", {})
    for stage, stats in doc.get("repeat_in_memory_ms", {}).items():
        p50_us = float(stats.get("median", 0.0)) * 1000.0
        p95_us = float(stats.get("p95", 0.0)) * 1000.0
        mx_us = float(stats.get("max", 0.0)) * 1000.0
        rows.append({
            "name": str(stage),
            "category": "helmet_asset",
            "tier": "startup_or_cold",
            "kind": "stage",
            "description": f"first loose read: {float(first.get(stage, 0.0)):.3f} ms",
            "site": "",
            "count": int(doc.get("repeat_samples", 21)),
            "calls_per_frame": 0.0,
            "min_us": p50_us,
            "p50_us": p50_us,
            "mean_us": p50_us,
            "self_mean_us": p50_us,
            "p95_us": p95_us,
            "p99_us": mx_us,
            "max_us": mx_us,
            "stddev_us": 0.0,
            "total_ms": p95_us / 1000.0,
            "self_total_ms": p95_us / 1000.0,
            "ops_per_sec": (1e6 / p50_us) if p50_us > 0 else 0.0,
            "frame_60hz_pct": 100.0 * p95_us / FRAME_60HZ_US,
            "allocs_per_op": 0.0,
            "self_allocs_per_op": 0.0,
            "alloc_bytes_per_op": 0.0,
            "self_alloc_bytes_per_op": 0.0,
            "total_self_allocs": 0.0,
            "jitter_ratio": (mx_us / p50_us) if p50_us > 1e-6 else 1.0,
            "budget_us": None,
            "passed": True,
            "threads": [],
        })
    return {
        "kind": "suit-protocol-helmet-asset",
        "source": str(source.resolve()),
        "meta": {
            "ground": doc.get("ground", ""),
            "outcome": doc.get("result", {}).get("outcome", ""),
            "passed": True,
        },
        "frames": None,
        "threads": [],
        "counters": [],
        "warnings": [],
        "rows": rows,
    }


def load_normalized(path: Path) -> dict[str, Any]:
    resolved = resolve_input(path)
    doc = load_json(resolved)
    kind = detect_kind(doc)
    if kind == "suit-protocol-offline-bench":
        return normalize_offline(doc, resolved)
    if kind == "suit-protocol-live-profile":
        return normalize_live(doc, resolved)
    return normalize_helmet_asset(doc, resolved)


def attach_comparison(current: dict[str, Any], baseline: dict[str, Any]) -> dict[str, Any]:
    base_map = {(r["name"], r["kind"]): r for r in baseline["rows"]}
    is_live = current["kind"] == "suit-protocol-live-profile"
    metric_key = "self_mean_us" if is_live else "p95_us"
    faster = 0
    slower = 0
    same = 0
    added = 0
    for r in current["rows"]:
        b = base_map.get((r["name"], r["kind"]))
        if not b:
            r["baseline_us"] = None
            r["delta_us"] = None
            r["delta_pct"] = None
            r["delta_allocs"] = None
            r["delta_status"] = "new"
            added += 1
            continue
        now_v = float(r[metric_key])
        base_v = float(b[metric_key])
        delta_us = now_v - base_v
        delta_pct = (100.0 * delta_us / base_v) if base_v > 1e-9 else (0.0 if abs(delta_us) <= 1e-9 else 100.0)
        delta_allocs = float(r["self_allocs_per_op"]) - float(b["self_allocs_per_op"])
        # Avoid flagging sub-50ns timer noise as regressions.
        meaningful = abs(delta_us) >= 0.05 or abs(delta_allocs) >= 0.05
        if meaningful and (delta_pct <= -5.0 or delta_allocs <= -0.5):
            status = "faster"
            faster += 1
        elif meaningful and (delta_pct >= 5.0 or delta_allocs >= 0.5):
            status = "slower"
            slower += 1
        else:
            status = "same"
            same += 1
        r["baseline_us"] = base_v
        r["delta_us"] = delta_us
        r["delta_pct"] = delta_pct
        r["delta_allocs"] = delta_allocs
        r["delta_status"] = status
    return {"metric": metric_key, "baseline_source": baseline["source"], "faster": faster, "slower": slower, "same": same, "new": added}


def build_findings(data: dict[str, Any]) -> list[dict[str, Any]]:
    findings: list[dict[str, Any]] = []
    is_live = data["kind"] == "suit-protocol-live-profile"
    for r in data["rows"]:
        if not r["passed"]:
            findings.append({
                "severity": "critical",
                "tag": "OVER_BUDGET",
                "name": r["name"],
                "detail": f"p95 {r['p95_us']:.2f} us exceeds budget {r['budget_us']:.2f} us",
            })
        is_hot = r["tier"].startswith("per_frame") or r["calls_per_frame"] >= 0.5
        if is_hot and r["self_allocs_per_op"] > 0.01:
            findings.append({
                "severity": "high" if r["self_allocs_per_op"] >= 1.0 else "medium",
                "tag": "HOT_PATH_ALLOC",
                "name": r["name"],
                "detail": f"{r['self_allocs_per_op']:.2f} heap allocs/call ({r['self_alloc_bytes_per_op']:.0f} B) in {r['tier']}",
            })
        if r["kind"] == "wait" and (r["max_us"] >= 100.0 or r["total_ms"] >= 1.0):
            findings.append({
                "severity": "high" if r["max_us"] >= 500.0 else "medium",
                "tag": "LOCK_WAIT",
                "name": r["name"],
                "detail": f"max wait {r['max_us']:.1f} us, total {r['total_ms']:.3f} ms ({r['count']} locks)",
            })
        if is_hot and r["frame_60hz_pct"] >= 1.0:
            findings.append({
                "severity": "high" if r["frame_60hz_pct"] >= 3.0 else "medium",
                "tag": "FRAME_BUDGET",
                "name": r["name"],
                "detail": f"{r['frame_60hz_pct']:.2f}% of a 16.67 ms (60 Hz) frame",
            })
        if is_live and r["max_us"] >= 2000.0 and r["kind"] != "wait":
            findings.append({
                "severity": "medium",
                "tag": "SPIKE_MAX",
                "name": r["name"],
                "detail": f"max spike {r['max_us'] / 1000.0:.3f} ms (mean {r['mean_us']:.1f} us, calls {r['count']})",
            })
        if not is_live and r["tier"] == "startup_or_cold" and r["p95_us"] >= 5000.0:
            findings.append({
                "severity": "info",
                "tag": "COLD_COST",
                "name": r["name"],
                "detail": f"p95 {r['p95_us'] / 1000.0:.2f} ms ({r['self_allocs_per_op']:.0f} allocs, {r['self_alloc_bytes_per_op'] / 1024.0:.1f} KiB)",
            })
        if r.get("delta_status") == "slower" and (r.get("delta_pct") or 0.0) >= 15.0:
            findings.append({
                "severity": "high",
                "tag": "REGRESSION",
                "name": r["name"],
                "detail": f"+{r['delta_pct']:.1f}% slower than baseline ({r['baseline_us']:.3f} -> {r['baseline_us'] + r['delta_us']:.3f} us)",
            })
    order = {"critical": 0, "high": 1, "medium": 2, "info": 3}
    findings.sort(key=lambda f: (order.get(f["severity"], 9), f["tag"], f["name"]))
    return findings


def category_summary(rows: list[dict[str, Any]], is_live: bool) -> list[dict[str, Any]]:
    groups: dict[str, dict[str, Any]] = {}
    for r in rows:
        cat = r["category"]
        g = groups.setdefault(cat, {
            "category": cat,
            "count": 0,
            "per_frame_p95_us": 0.0,
            "self_total_ms": 0.0,
            "max_p95_us": 0.0,
            "allocating_hot": 0,
            "total_self_allocs": 0.0,
        })
        g["count"] += 1
        g["self_total_ms"] += r["self_total_ms"]
        g["max_p95_us"] = max(g["max_p95_us"], r["p95_us"])
        if r["tier"].startswith("per_frame"):
            g["per_frame_p95_us"] += r["p95_us"]
            if r["self_allocs_per_op"] > 0.01:
                g["allocating_hot"] += 1
        g["total_self_allocs"] += r["total_self_allocs"]
    out = list(groups.values())
    if is_live:
        out.sort(key=lambda g: -g["self_total_ms"])
    else:
        out.sort(key=lambda g: -g["per_frame_p95_us"])
    return out


def sort_rows(rows: list[dict[str, Any]], sort_by: str, is_live: bool) -> list[dict[str, Any]]:
    key_map = {
        "auto": (lambda r: r["self_total_ms"]) if is_live else (lambda r: r["p95_us"]),
        "p95": lambda r: r["p95_us"],
        "p50": lambda r: r["p50_us"],
        "mean": lambda r: r["mean_us"],
        "self": lambda r: r["self_total_ms"] if is_live else r["self_mean_us"],
        "total": lambda r: r["total_ms"],
        "max": lambda r: r["max_us"],
        "allocs": lambda r: r["self_allocs_per_op"],
        "bytes": lambda r: r["self_alloc_bytes_per_op"],
        "count": lambda r: r["count"],
        "per_frame": lambda r: r["frame_60hz_pct"],
        "jitter": lambda r: r["jitter_ratio"],
        "delta": lambda r: r.get("delta_pct") if r.get("delta_pct") is not None else -1e9,
    }
    fn = key_map[sort_by]
    return sorted(rows, key=fn, reverse=True)


def render_console(data: dict[str, Any], rows: list[dict[str, Any]], cats: list[dict[str, Any]],
                   findings: list[dict[str, Any]], comp: dict[str, Any] | None, top: int) -> None:
    is_live = data["kind"] == "suit-protocol-live-profile"
    meta = data["meta"]
    print("=" * 98)
    if is_live:
        print(f"SUIT PROTOCOL LIVE PROFILE AUDIT | {meta.get('plugin')} {meta.get('dllVersion')} on Starfield {meta.get('gameVersion')}")
        print(f"  label='{meta.get('label')}' mode={meta.get('mode')} reason={meta.get('reason')} duration={meta.get('durationMs', 0)/1000.0:.1f}s")
    else:
        print(f"SUIT PROTOCOL OFFLINE PERFORMANCE AUDIT | {len(data['rows'])} workloads | budgets={'PASS' if meta.get('passed') else 'FAIL'}")
    print(f"  source: {data['source']}")
    if comp:
        print(f"  baseline: {comp['baseline_source']}")
        print(f"  diff ({comp['metric']}): {comp['faster']} faster, {comp['slower']} slower, {comp['same']} unchanged, {comp['new']} new")
    print("=" * 98)

    if is_live and data["frames"]:
        fr = data["frames"]
        fm = fr.get("frameMs", {})
        mm = fr.get("modMsPerFrame", {})
        mmain = fr.get("modMainMsPerFrame", {})
        mwork = fr.get("modWorkerMsPerFrame", {})
        print(f"\nFrames: {fr.get('count', 0)} timed, {fr.get('gaps', 0)} gaps ({fr.get('gapMs', 0.0):.0f} ms)")
        print(f"  {'Metric':<22} {'Mean':>9} {'P50':>9} {'P95':>9} {'P99':>9} {'Max':>9}")
        for label, d in (("Frame wall ms", fm), ("Mod total ms/frame", mm), ("Mod main ms/frame", mmain), ("Mod worker ms/frame", mwork)):
            print(f"  {label:<22} {d.get('mean',0):9.3f} {d.get('p50',0):9.3f} {d.get('p95',0):9.3f} {d.get('p99',0):9.3f} {d.get('max',0):9.3f}")

    print("\nCategory Rollup:")
    if is_live:
        print(f"  {'Category':<16} {'Scopes':>6} {'Self ms':>11} {'Max Spike us':>13} {'Self Allocs':>12}")
        for c in cats:
            print(f"  {c['category']:<16} {c['count']:>6} {c['self_total_ms']:11.3f} {c['max_p95_us']:13.1f} {c['total_self_allocs']:12.0f}")
    else:
        print(f"  {'Category':<16} {'Items':>6} {'Sum Per-Frame p95':>18} {'Max p95 us':>13} {'Hot Allocating':>15}")
        for c in cats:
            print(f"  {c['category']:<16} {c['count']:>6} {c['per_frame_p95_us']:15.3f} us {c['max_p95_us']:13.2f} {c['allocating_hot']:>15}")

    if findings:
        print(f"\nEfficiency Audit Findings ({len(findings)}):")
        for f in findings[:20]:
            print(f"  [{f['severity'].upper():<8}] {f['tag']:<15} {f['name']:<34} {f['detail']}")
        if len(findings) > 20:
            print(f"  ... and {len(findings) - 20} more (see HTML/JSON report)")

    shown = rows[:top]
    print(f"\nTop {len(shown)} of {len(rows)} Functions / Scopes:")
    if is_live:
        hdr = f"  {'Scope':<34} {'Cat':<12} {'Calls/F':>7} {'Self ms':>9} {'Mean us':>9} {'P95 us':>9} {'Max us':>9} {'SAllocs':>7}"
        if comp:
            hdr += f" {'Delta%':>8}"
        print(hdr)
        for r in shown:
            line = (f"  {r['name']:<34} {r['category']:<12} {r['calls_per_frame']:7.2f} {r['self_total_ms']:9.3f} "
                    f"{r['mean_us']:9.2f} {r['p95_us']:9.2f} {r['max_us']:9.1f} {r['self_allocs_per_op']:7.2f}")
            if comp:
                dp = r.get("delta_pct")
                line += f" {dp:+7.1f}%" if dp is not None else "      new"
            print(line)
    else:
        hdr = f"  {'Workload':<34} {'Cat':<12} {'Tier':<18} {'P50 us':>9} {'P95 us':>9} {'Max us':>9} {'Allocs':>7} {'Bytes':>8} {'60Hz%':>6}"
        if comp:
            hdr += f" {'Delta%':>8}"
        print(hdr)
        for r in shown:
            tier_short = r["tier"].replace("per_frame_", "pf_")
            line = (f"  {r['name']:<34} {r['category']:<12} {tier_short:<18} {r['p50_us']:9.3f} {r['p95_us']:9.3f} "
                    f"{r['max_us']:9.3f} {r['self_allocs_per_op']:7.2f} {r['self_alloc_bytes_per_op']:8.0f} {r['frame_60hz_pct']:5.2f}%")
            if comp:
                dp = r.get("delta_pct")
                line += f" {dp:+7.1f}%" if dp is not None else "      new"
            print(line)

    for w in data.get("warnings", []):
        print(f"\nWARNING: {w}")


def render_html(data: dict[str, Any], rows: list[dict[str, Any]], cats: list[dict[str, Any]],
                findings: list[dict[str, Any]], comp: dict[str, Any] | None) -> str:
    payload = json.dumps({
        "kind": data["kind"],
        "source": data["source"],
        "meta": data["meta"],
        "frames": data["frames"],
        "threads": data["threads"],
        "counters": data["counters"],
        "warnings": data["warnings"],
        "categories": cats,
        "findings": findings,
        "comparison": comp,
        "rows": rows,
    })
    title = "Suit Protocol Performance Audit Dashboard"
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8" />
<meta name="viewport" content="width=device-width, initial-scale=1" />
<title>{html.escape(title)}</title>
<style>
  :root {{
    --bg: #0d1117; --panel: #161b22; --panel-2: #1f2630; --border: #30363d;
    --text: #e6edf3; --muted: #8b949e; --accent: #58a6ff;
    --good: #3fb950; --warn: #d29922; --bad: #f85149; --info: #79c0ff;
  }}
  * {{ box-sizing: border-box; }}
  body {{ margin: 0; font: 14px/1.45 -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif; background: var(--bg); color: var(--text); }}
  header {{ padding: 20px 28px; border-bottom: 1px solid var(--border); background: linear-gradient(180deg, #131922, #0d1117); }}
  h1 {{ margin: 0 0 6px; font-size: 20px; font-weight: 600; }}
  .sub {{ color: var(--muted); font-size: 12px; font-family: ui-monospace, SFMono-Regular, Consolas, monospace; }}
  main {{ padding: 20px 28px 48px; max-width: 1580px; margin: 0 auto; }}
  .kpis {{ display: grid; grid-template-columns: repeat(auto-fit, minmax(210px, 1fr)); gap: 12px; margin-bottom: 18px; }}
  .kpi {{ background: var(--panel); border: 1px solid var(--border); border-radius: 8px; padding: 14px 16px; }}
  .kpi .lbl {{ color: var(--muted); font-size: 11px; text-transform: uppercase; letter-spacing: 0.06em; }}
  .kpi .val {{ font-size: 22px; font-weight: 600; margin-top: 4px; font-variant-numeric: tabular-nums; }}
  .kpi .hint {{ color: var(--muted); font-size: 12px; margin-top: 2px; }}
  .grid2 {{ display: grid; grid-template-columns: 1.15fr 1fr; gap: 16px; margin-bottom: 18px; }}
  @media (max-width: 1000px) {{ .grid2 {{ grid-template-columns: 1fr; }} }}
  .card {{ background: var(--panel); border: 1px solid var(--border); border-radius: 8px; padding: 16px; margin-bottom: 16px; }}
  .card h2 {{ margin: 0 0 12px; font-size: 15px; font-weight: 600; }}
  .bar-row {{ display: grid; grid-template-columns: 120px 1fr 125px; align-items: center; gap: 10px; margin: 7px 0; font-size: 13px; }}
  .bar-track {{ height: 10px; background: var(--panel-2); border-radius: 999px; overflow: hidden; }}
  .bar-fill {{ height: 100%; background: linear-gradient(90deg, #1f6feb, #58a6ff); border-radius: 999px; }}
  .finding {{ display: flex; gap: 10px; align-items: baseline; padding: 6px 8px; border-radius: 6px; margin-bottom: 5px; background: var(--panel-2); font-size: 12.5px; }}
  .badge {{ display: inline-block; padding: 1px 7px; border-radius: 999px; font-size: 11px; font-weight: 600; text-transform: uppercase; white-space: nowrap; }}
  .sev-critical {{ background: rgba(248,81,73,.2); color: var(--bad); border: 1px solid rgba(248,81,73,.4); }}
  .sev-high {{ background: rgba(248,81,73,.16); color: #ff7b72; }}
  .sev-medium {{ background: rgba(210,153,34,.18); color: var(--warn); }}
  .sev-info {{ background: rgba(88,166,255,.15); color: var(--info); }}
  .delta-faster {{ color: var(--good); font-weight: 600; }}
  .delta-slower {{ color: var(--bad); font-weight: 600; }}
  .delta-same {{ color: var(--muted); }}
  .controls {{ display: flex; flex-wrap: wrap; gap: 10px; align-items: center; margin-bottom: 12px; }}
  input[type=search], select {{ background: var(--panel-2); border: 1px solid var(--border); color: var(--text); border-radius: 6px; padding: 6px 10px; font-size: 13px; }}
  input[type=search] {{ min-width: 260px; }}
  label.chk {{ display: inline-flex; gap: 6px; align-items: center; color: var(--muted); font-size: 13px; cursor: pointer; }}
  .table-wrap {{ overflow-x: auto; }}
  table {{ width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; font-size: 12.5px; }}
  th, td {{ padding: 8px 10px; border-bottom: 1px solid var(--border); text-align: right; white-space: nowrap; }}
  th:first-child, td:first-child, th:nth-child(2), td:nth-child(2), th:nth-child(3), td:nth-child(3) {{ text-align: left; }}
  th {{ color: var(--muted); font-weight: 600; cursor: pointer; user-select: none; position: sticky; top: 0; background: var(--panel); }}
  th:hover {{ color: var(--text); }}
  tr:hover td {{ background: rgba(88,166,255,.06); }}
  .mono {{ font-family: ui-monospace, SFMono-Regular, Consolas, monospace; }}
  .desc {{ color: var(--muted); font-size: 11.5px; max-width: 360px; overflow: hidden; text-overflow: ellipsis; }}
  .alloc-hot {{ color: var(--warn); font-weight: 600; }}
  .pct-bar {{ display: inline-block; width: 48px; height: 6px; background: var(--panel-2); border-radius: 4px; vertical-align: middle; margin-right: 6px; overflow: hidden; }}
  .pct-bar > span {{ display: block; height: 100%; background: var(--accent); }}
  .over {{ color: var(--bad); font-weight: 600; }}
  .ok {{ color: var(--good); }}
</style>
</head>
<body>
<header>
  <h1>{html.escape(title)}</h1>
  <div class="sub" id="subtitle"></div>
</header>
<main>
  <section class="kpis" id="kpis"></section>
  <div class="grid2">
    <section class="card">
      <h2>Category Breakdown</h2>
      <div id="categories"></div>
    </section>
    <section class="card">
      <h2>Automated Efficiency Findings</h2>
      <div id="findings"></div>
    </section>
  </div>
  <section class="card" id="threadsCard" style="display:none">
    <h2>Per-Thread Breakdown</h2>
    <div class="table-wrap"><table id="threadsTable"></table></div>
  </section>
  <section class="card">
    <h2>All Instrumented Functions &amp; Workloads</h2>
    <div class="controls">
      <input id="search" type="search" placeholder="Filter by function, category, description..." />
      <select id="catFilter"><option value="">All categories</option></select>
      <select id="tierFilter"><option value="">All frequency tiers</option></select>
      <label class="chk"><input id="allocOnly" type="checkbox" /> Heap allocations &gt; 0 only</label>
      <label class="chk"><input id="hotOnly" type="checkbox" /> Per-frame hot paths only</label>
      <span class="sub" id="rowCount"></span>
    </div>
    <div class="table-wrap"><table id="mainTable"></table></div>
  </section>
</main>
<script>
const DATA = {payload};
const isLive = DATA.kind === "suit-protocol-live-profile";
const hasComp = !!DATA.comparison;

document.getElementById("subtitle").textContent = isLive
  ? `${{DATA.meta.plugin}} ${{DATA.meta.dllVersion}} | Starfield ${{DATA.meta.gameVersion}} | label=${{DATA.meta.label}} | mode=${{DATA.meta.mode}} | ${{DATA.source}}`
  : `${{DATA.kind}} | ${{DATA.rows.length}} workloads | budgets=${{DATA.meta.passed ? "PASS" : "FAIL"}} | ${{DATA.source}}`;

function fmtUs(v) {{
  if (v == null || !isFinite(v)) return "-";
  if (v >= 10000) return (v / 1000).toFixed(2) + " ms";
  if (v >= 100) return v.toFixed(1) + " us";
  return v.toFixed(3) + " us";
}}

function renderKpis() {{
  const el = document.getElementById("kpis");
  const hotAllocs = DATA.rows.filter(r => (r.tier.startsWith("per_frame") || r.calls_per_frame >= 0.5) && r.self_allocs_per_op > 0.01);
  const cards = [];
  if (isLive && DATA.frames) {{
    const mm = DATA.frames.modMsPerFrame || {{}};
    const mmain = DATA.frames.modMainMsPerFrame || {{}};
    const mwork = DATA.frames.modWorkerMsPerFrame || {{}};
    cards.push(["Timed Frames", String(DATA.frames.count || 0), `${{DATA.frames.gaps || 0}} gaps excluded`]);
    cards.push(["Mod Total ms/frame", `${{(mm.p95 || 0).toFixed(3)}} ms`, `mean ${{(mm.mean || 0).toFixed(3)}} | max ${{(mm.max || 0).toFixed(3)}}`]);
    cards.push(["Main vs Worker (mean)", `${{(mmain.mean || 0).toFixed(3)}} / ${{(mwork.mean || 0).toFixed(3)}} ms`, "game main / animation+fit workers"]);
  }} else {{
    const pfSum = DATA.rows.filter(r => r.tier.startsWith("per_frame")).reduce((a, r) => a + r.p95_us, 0);
    const topHot = DATA.rows.filter(r => r.tier.startsWith("per_frame")).sort((a, b) => b.p95_us - a.p95_us)[0];
    cards.push(["Workloads Audited", String(DATA.rows.length), `${{DATA.categories.length}} subsystem categories`]);
    cards.push(["Sum of Per-Frame Kernels", fmtUs(pfSum), `${{(100 * pfSum / 16666.67).toFixed(2)}}% of one 60 Hz frame`]);
    cards.push(["Heaviest Per-Frame Kernel", topHot ? topHot.name : "-", topHot ? `p95 ${{fmtUs(topHot.p95_us)}}` : ""]);
  }}
  cards.push(["Hot-Path Allocating Sites", String(hotAllocs.length), hotAllocs.length ? "prime zero-alloc targets" : "all hot paths zero-alloc"]);
  cards.push(["Audit Findings", String(DATA.findings.length), DATA.meta.passed ? "all gated budgets passed" : "BUDGET FAILURE"]);
  if (hasComp) {{
    const c = DATA.comparison;
    cards.push(["Baseline Diff", `${{c.faster}} faster / ${{c.slower}} slower`, `${{c.same}} unchanged, ${{c.new}} new`]);
  }}
  el.innerHTML = cards.map(([lbl, val, hint]) =>
    `<div class="kpi"><div class="lbl">${{lbl}}</div><div class="val">${{val}}</div><div class="hint">${{hint}}</div></div>`
  ).join("");
}}

function renderCategories() {{
  const el = document.getElementById("categories");
  const maxVal = Math.max(1e-9, ...DATA.categories.map(c => isLive ? c.self_total_ms : c.per_frame_p95_us));
  el.innerHTML = DATA.categories.map(c => {{
    const v = isLive ? c.self_total_ms : c.per_frame_p95_us;
    const pct = Math.min(100, (100 * v) / maxVal);
    const right = isLive ? `${{c.self_total_ms.toFixed(3)}} ms (${{c.count}})` : `${{fmtUs(c.per_frame_p95_us)}} (${{c.count}})`;
    return `<div class="bar-row"><span class="mono">${{c.category}}</span><div class="bar-track"><div class="bar-fill" style="width:${{pct.toFixed(1)}}%"></div></div><span class="mono" style="text-align:right">${{right}}</span></div>`;
  }}).join("");
}}

function renderFindings() {{
  const el = document.getElementById("findings");
  if (!DATA.findings.length) {{
    el.innerHTML = `<div class="sub">No efficiency warnings flagged.</div>`;
    return;
  }}
  el.innerHTML = DATA.findings.slice(0, 14).map(f =>
    `<div class="finding"><span class="badge sev-${{f.severity}}">${{f.tag}}</span><span class="mono">${{f.name}}</span><span style="color:var(--muted)">${{f.detail}}</span></div>`
  ).join("");
}}

function renderThreads() {{
  if (!isLive || !DATA.threads.length) return;
  document.getElementById("threadsCard").style.display = "block";
  const rows = [...DATA.threads].sort((a, b) => (b.selfMs || 0) - (a.selfMs || 0));
  document.getElementById("threadsTable").innerHTML = `<thead><tr><th>Thread</th><th>OS TID</th><th>Role</th><th>Scope Calls</th><th>Self Time (ms)</th><th>Self Allocs</th><th>Trace Events</th></tr></thead><tbody>` +
    rows.map(t => `<tr><td class="mono">${{t.name}}</td><td>${{t.osTid}}</td><td>${{t.isMain ? "Game Main" : "Worker"}}</td><td>${{t.scopeCalls || 0}}</td><td>${{(t.selfMs || 0).toFixed(3)}}</td><td>${{t.selfAllocs || 0}}</td><td>${{t.events || 0}}${{t.wrapped ? " (wrapped)" : ""}}</td></tr>`).join("") + `</tbody>`;
}}

let sortCol = isLive ? "self_total_ms" : "p95_us";
let sortDesc = true;

const catSelect = document.getElementById("catFilter");
[...new Set(DATA.rows.map(r => r.category))].sort().forEach(c => {{
  const o = document.createElement("option"); o.value = c; o.textContent = c; catSelect.appendChild(o);
}});
const tierSelect = document.getElementById("tierFilter");
[...new Set(DATA.rows.map(r => r.tier))].sort().forEach(t => {{
  const o = document.createElement("option"); o.value = t; o.textContent = t; tierSelect.appendChild(o);
}});

function renderTable() {{
  const q = document.getElementById("search").value.trim().toLowerCase();
  const cat = catSelect.value;
  const tier = tierSelect.value;
  const allocOnly = document.getElementById("allocOnly").checked;
  const hotOnly = document.getElementById("hotOnly").checked;

  let filtered = DATA.rows.filter(r => {{
    if (cat && r.category !== cat) return false;
    if (tier && r.tier !== tier) return false;
    if (allocOnly && !(r.self_allocs_per_op > 0.001)) return false;
    if (hotOnly && !(r.tier.startsWith("per_frame") || r.calls_per_frame >= 0.5)) return false;
    if (q && !(r.name.toLowerCase().includes(q) || r.category.toLowerCase().includes(q) || (r.description || "").toLowerCase().includes(q))) return false;
    return true;
  }});

  filtered.sort((a, b) => {{
    const av = a[sortCol] ?? -1e18, bv = b[sortCol] ?? -1e18;
    if (typeof av === "string") return sortDesc ? bv.localeCompare(av) : av.localeCompare(bv);
    return sortDesc ? (bv - av) : (av - bv);
  }});
  document.getElementById("rowCount").textContent = `Showing ${{filtered.length}} / ${{DATA.rows.length}}`;

  const cols = isLive ? [
    ["name", "Scope"], ["category", "Category"], ["tier", "Tier"],
    ["calls_per_frame", "Calls/Frame"], ["self_total_ms", "Self ms"], ["total_ms", "Total ms"],
    ["mean_us", "Mean"], ["p95_us", "P95"], ["max_us", "Max"],
    ["self_allocs_per_op", "Self Allocs/Call"], ["self_alloc_bytes_per_op", "Self Bytes/Call"],
    ["frame_60hz_pct", "60 Hz %"]
  ] : [
    ["name", "Workload"], ["category", "Category"], ["tier", "Tier"],
    ["p50_us", "P50"], ["p95_us", "P95"], ["max_us", "Max"], ["stddev_us", "StdDev"],
    ["self_allocs_per_op", "Allocs/Op"], ["self_alloc_bytes_per_op", "Bytes/Op"],
    ["frame_60hz_pct", "60 Hz %"], ["budget_us", "Budget"]
  ];
  if (hasComp) cols.push(["delta_pct", "vs Baseline"]);

  const thead = `<thead><tr>` + cols.map(([k, lbl]) =>
    `<th data-col="${{k}}">${{lbl}}${{sortCol === k ? (sortDesc ? " ▼" : " ▲") : ""}}</th>`
  ).join("") + `</tr></thead>`;

  const tbody = `<tbody>` + filtered.map(r => {{
    const isHot = r.tier.startsWith("per_frame") || r.calls_per_frame >= 0.5;
    const allocCls = isHot && r.self_allocs_per_op > 0.01 ? "alloc-hot" : "";
    const pctW = Math.min(100, r.frame_60hz_pct * 10);
    const cells = cols.map(([k]) => {{
      if (k === "name") return `<td class="mono">${{r.name}}<div class="desc">${{r.description || ""}}</div></td>`;
      if (k === "category" || k === "tier") return `<td class="mono">${{r[k]}}</td>`;
      if (k === "calls_per_frame") return `<td>${{r.calls_per_frame.toFixed(2)}}</td>`;
      if (k === "self_total_ms" || k === "total_ms") return `<td>${{r[k].toFixed(3)}}</td>`;
      if (k === "p50_us" || k === "mean_us" || k === "p95_us" || k === "max_us" || k === "stddev_us") return `<td class="${{k === "p95_us" && !r.passed ? "over" : ""}}">${{fmtUs(r[k])}}</td>`;
      if (k === "self_allocs_per_op") return `<td class="${{allocCls}}">${{r[k].toFixed(2)}}</td>`;
      if (k === "self_alloc_bytes_per_op") return `<td class="${{allocCls}}">${{Math.round(r[k])}} B</td>`;
      if (k === "frame_60hz_pct") return `<td><span class="pct-bar"><span style="width:${{pctW.toFixed(1)}}%"></span></span>${{r[k].toFixed(2)}}%</td>`;
      if (k === "budget_us") return r.budget_us == null ? `<td style="color:var(--muted)">audit</td>` : `<td class="${{r.passed ? "ok" : "over"}}">${{fmtUs(r.budget_us)}}</td>`;
      if (k === "delta_pct") {{
        if (r.delta_pct == null) return `<td class="delta-same">new</td>`;
        const cls = r.delta_status === "faster" ? "delta-faster" : (r.delta_status === "slower" ? "delta-slower" : "delta-same");
        return `<td class="${{cls}}">${{r.delta_pct >= 0 ? "+" : ""}}${{r.delta_pct.toFixed(1)}}%</td>`;
      }}
      return `<td>${{r[k]}}</td>`;
    }}).join("");
    return `<tr>${{cells}}</tr>`;
  }}).join("") + `</tbody>`;

  const tbl = document.getElementById("mainTable");
  tbl.innerHTML = thead + tbody;
  tbl.querySelectorAll("th").forEach(th => th.addEventListener("click", () => {{
    const c = th.dataset.col;
    if (sortCol === c) sortDesc = !sortDesc;
    else {{ sortCol = c; sortDesc = (c !== "name" && c !== "category" && c !== "tier"); }}
    renderTable();
  }}));
}}

["search", "catFilter", "tierFilter", "allocOnly", "hotOnly"].forEach(id => {{
  document.getElementById(id).addEventListener("input", renderTable);
  document.getElementById(id).addEventListener("change", renderTable);
}});

renderKpis();
renderCategories();
renderFindings();
renderThreads();
renderTable();
</script>
</body>
</html>
"""


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path, help="Offline bench JSON, live *.stats.json, helmet-asset JSON, or profiles directory")
    parser.add_argument("--compare", type=Path, help="Baseline JSON/directory for before-vs-after comparison")
    parser.add_argument("--sort", default="auto",
                        choices=("auto", "p95", "p50", "mean", "self", "total", "max", "allocs", "bytes", "count", "per_frame", "jitter", "delta"))
    parser.add_argument("--top", type=int, default=35, help="Rows to print in console summary (default 35)")
    parser.add_argument("--category", default="", help="Filter to one category")
    parser.add_argument("--tier", default="", help="Filter to one frequency tier")
    parser.add_argument("--filter", default="", help="Case-insensitive substring filter")
    parser.add_argument("--only-allocating", action="store_true", help="Show only items with >0 heap allocations/call")
    parser.add_argument("--html", type=Path, help="Write standalone interactive HTML dashboard")
    parser.add_argument("--json", dest="json_out", type=Path, help="Write normalized audit JSON")
    parser.add_argument("--fail-on-regression", type=float, default=None,
                        help="Exit nonzero if any compared item regressed by more than this percentage")
    args = parser.parse_args(argv)

    data = load_normalized(args.input)
    comp = None
    if args.compare:
        baseline = load_normalized(args.compare)
        comp = attach_comparison(data, baseline)

    is_live = data["kind"] == "suit-protocol-live-profile"
    rows = data["rows"]
    if args.category:
        rows = [r for r in rows if args.category.lower() in r["category"].lower()]
    if args.tier:
        rows = [r for r in rows if args.tier.lower() in r["tier"].lower()]
    if args.filter:
        q = args.filter.lower()
        rows = [r for r in rows if q in r["name"].lower() or q in r["category"].lower() or q in r["description"].lower()]
    if args.only_allocating:
        rows = [r for r in rows if r["self_allocs_per_op"] > 0.001]

    sorted_rows = sort_rows(rows, args.sort, is_live)
    cats = category_summary(data["rows"], is_live)
    findings = build_findings(data)

    render_console(data, sorted_rows, cats, findings, comp, args.top)

    if args.html:
        args.html.parent.mkdir(parents=True, exist_ok=True)
        args.html.write_text(render_html(data, sorted_rows, cats, findings, comp), encoding="utf-8")
        print(f"\nHTML audit dashboard -> {args.html.resolve()}")

    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(json.dumps({
            "kind": data["kind"],
            "source": data["source"],
            "meta": data["meta"],
            "frames": data["frames"],
            "categories": cats,
            "findings": findings,
            "comparison": comp,
            "rows": sorted_rows,
        }, indent=2) + "\n", encoding="utf-8")
        print(f"Audit JSON -> {args.json_out.resolve()}")

    if not data["meta"].get("passed", True):
        return 1
    if args.fail_on_regression is not None and comp:
        regressed = [r for r in data["rows"] if r.get("delta_status") == "slower" and (r.get("delta_pct") or 0.0) > args.fail_on_regression]
        if regressed:
            print(f"\nFAIL: {len(regressed)} regression(s) exceeded +{args.fail_on_regression:.1f}% threshold")
            return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
