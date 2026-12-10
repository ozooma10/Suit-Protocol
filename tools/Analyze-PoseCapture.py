"""Analyze a Suit Protocol F10/F11 pose & mesh CSV telemetry capture.

Usage:
    python tools/Analyze-PoseCapture.py [path/to/pose_YYYYMMDD_HHMMSS.csv]
    python tools/Analyze-PoseCapture.py --latest [--window 6] [--rot-thresh 8.0] [--pos-thresh 15.0]
"""
from __future__ import annotations

import argparse
import csv
import math
from pathlib import Path
import sys


DEFAULT_DIR = Path.home() / "Documents/My Games/Starfield/SFSE/Logs/Suit Protocol"

LOCAL_ROT_COLS = [
    ("C_Hips", "hips_drot_deg"),
    ("C_Spine", "spine_drot_deg"),
    ("C_Spine1", "spine1_drot_deg"),
    ("C_Spine2", "spine2_drot_deg"),
    ("C_Chest", "chest_dlrot_deg"),
    ("C_Head", "head_dlrot_deg"),
    ("L_Biceps", "l_biceps_dlrot_deg"),
    ("L_Forearm", "l_forearm_dlrot_deg"),
    ("L_Wrist", "l_wrist_dlrot_deg"),
    ("R_Clavicle", "r_clav_dlrot_deg"),
    ("R_Biceps", "r_biceps_dlrot_deg"),
    ("R_Forearm", "r_forearm_dlrot_deg"),
    ("R_Wrist", "r_wrist_dlrot_deg"),
    ("R_Wrist_Twist", "r_wrist_twist_dlrot_deg"),
    ("R_AnimObject1", "carrier_dlrot_deg"),
]


def _f(row: dict[str, str], key: str, default: float = 0.0) -> float:
    try:
        return float(row[key])
    except (KeyError, ValueError):
        return default


def _i(row: dict[str, str], key: str, default: int = 0) -> int:
    try:
        return int(row[key])
    except (KeyError, ValueError):
        return default


def _wrap_deg(delta: float) -> float:
    while delta > 180.0:
        delta -= 360.0
    while delta < -180.0:
        delta += 360.0
    return delta


def find_latest_csv(directory: Path) -> Path:
    if not directory.is_dir():
        raise FileNotFoundError(f"Capture directory not found: {directory}")
    files = sorted(directory.glob("pose_*.csv"), key=lambda p: p.stat().st_mtime, reverse=True)
    if not files:
        raise FileNotFoundError(f"No pose_*.csv captures found in {directory}")
    return files[0]


def format_row_brief(r: dict[str, str], prev: dict[str, str] | None) -> str:
    fr = _i(r, "frame")
    t = _f(r, "time_s")
    dt = _f(r, "dt_ms")
    node = r.get("node_id", "") or "-"
    if node.startswith("suitprotocol.route.helmet."):
        node = node.removeprefix("suitprotocol.route.helmet.")
    cf = _f(r, "clip_frame", -1.0)
    cues = r.get("cues", "")
    el_mm = _f(r, "r_elbow_dpos_mm")
    wr_mm = _f(r, "r_wrist_dpos_mm")
    ao_mm = _f(r, "carrier_dpos_mm")
    ch_rot = _f(r, "chest_dlrot_deg")
    rb = _f(r, "r_biceps_dlrot_deg")
    rf = _f(r, "r_forearm_dlrot_deg")
    rw = _f(r, "r_wrist_dlrot_deg")
    rtw = _f(r, "r_wrist_twist_dlrot_deg")
    pole_az = _f(r, "r_pole_az_deg")
    pole_el = _f(r, "r_pole_el_deg")
    pole_jump = ""
    if prev is not None:
        dp_az = _wrap_deg(pole_az - _f(prev, "r_pole_az_deg"))
        dp_el = pole_el - _f(prev, "r_pole_el_deg")
        dp = math.hypot(dp_az, dp_el)
        if dp >= 6.0:
            pole_jump = f" poleΔ={dp:.1f}°"
    gap = _f(r, "prop_proxy_gap_mm", -1.0)
    gap_s = f" gap={gap:.1f}mm/{_f(r,'prop_proxy_ang_deg'):.1f}°" if gap >= 0.0 else ""
    cue_s = f" [{cues}]" if cues else ""
    return (
        f"f{fr:04d} t={t:6.3f}s dt={dt:4.1f}ms {node:26s} cF={cf:5.1f} | "
        f"dPos(mm) El={el_mm:5.1f} Wr={wr_mm:5.1f} Ao={ao_mm:5.1f} | "
        f"dRot(°) Ch={ch_rot:4.1f} RB={rb:4.1f} RF={rf:4.1f} RW={rw:4.1f} Tw={rtw:4.1f}"
        f"{pole_jump}{gap_s}{cue_s}"
    )


def analyze(path: Path, rot_thresh: float, pos_thresh: float, window: int) -> None:
    with path.open("r", encoding="utf-8", newline="") as f:
        rows = list(csv.DictReader(f))
    if not rows:
        print(f"{path}: 0 rows")
        return

    dur = _f(rows[-1], "time_s")
    print(f"=== Suit Protocol Pose Capture: {path.name} ({len(rows)} frames, {dur:.2f}s) ===")

    # 1. Lifecycle timeline (node changes, cues, markers, overlap windows)
    print("\n--- Lifecycle Events & Transitions ---")
    prev_node = None
    prev_phase = None
    transition_frames: list[int] = []
    for idx, r in enumerate(rows):
        node = r.get("node_id", "")
        phase = r.get("phase", "")
        cues = r.get("cues", "")
        if idx == 0 or node != prev_node or phase != prev_phase or cues:
            if idx > 0 and node != prev_node:
                transition_frames.append(idx)
            print("  " + format_row_brief(r, rows[idx - 1] if idx > 0 else None))
        prev_node = node
        prev_phase = phase

    # 2. All spikes exceeding thresholds
    print(f"\n--- Detected Snaps / Spikes (local rot >= {rot_thresh:.1f}° OR pos step >= {pos_thresh:.1f} mm) ---")
    spike_count = 0
    for idx in range(1, len(rows)):
        r = rows[idx]
        prev = rows[idx - 1]
        big_rots = [(name, _f(r, col)) for name, col in LOCAL_ROT_COLS if _f(r, col) >= rot_thresh]
        el_mm = _f(r, "r_elbow_dpos_mm")
        wr_mm = _f(r, "r_wrist_dpos_mm")
        ao_mm = _f(r, "carrier_dpos_mm")
        prop_mm = _f(r, "prop_dpos_mm") if _i(r, "prop_vis") else 0.0
        proxy_mm = _f(r, "proxy_dpos_mm") if _i(r, "proxy_vis") else 0.0
        max_pos = max(el_mm, wr_mm, ao_mm, prop_mm, proxy_mm)
        if big_rots or max_pos >= pos_thresh:
            spike_count += 1
            rot_summary = ", ".join(f"{n}:{v:.1f}°" for n, v in sorted(big_rots, key=lambda x: -x[1])[:5])
            print("  " + format_row_brief(r, prev))
            if rot_summary:
                print(f"      rotations: {rot_summary}")
            if prop_mm >= pos_thresh or proxy_mm >= pos_thresh:
                print(f"      meshes:    prop={prop_mm:.1f}mm/{_f(r,'prop_drot_deg'):.1f}°  proxy={proxy_mm:.1f}mm/{_f(r,'proxy_drot_deg'):.1f}°")
    if spike_count == 0:
        print("  (none)")

    # 3. Frame-by-frame windows around every node transition
    if transition_frames and window > 0:
        print(f"\n--- Node Transition Windows (+/- {window} frames) ---")
        for tf in transition_frames:
            n_before = rows[tf - 1].get("node_id", "") or "(none)"
            n_after = rows[tf].get("node_id", "") or "(none)"
            print(f"\n  Transition at f{tf:04d}: {n_before} -> {n_after}")
            lo = max(0, tf - window)
            hi = min(len(rows) - 1, tf + window)
            for i in range(lo, hi + 1):
                mark = ">>" if i == tf else "  "
                print(f"  {mark} " + format_row_brief(rows[i], rows[i - 1] if i > 0 else None))

    # 4. Handoff overlap summary (both hand prop and hip proxy visible)
    overlaps = [r for r in rows if _f(r, "prop_proxy_gap_mm", -1.0) >= 0.0]
    if overlaps:
        print(f"\n--- Hand-Prop / Hip-Proxy Overlap Frames ({len(overlaps)}) ---")
        for r in overlaps:
            print(
                f"  f{_i(r,'frame'):04d} node={r.get('node_id','')} cF={_f(r,'clip_frame'):.1f} "
                f"gap={_f(r,'prop_proxy_gap_mm'):.1f}mm ang={_f(r,'prop_proxy_ang_deg'):.1f}° "
                f"pickupBlend={_i(r,'pickup_blend')} handoff={r.get('stow_handoff','')} cues=[{r.get('cues','')}]"
            )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv_path", nargs="?", type=Path, help="Path to pose_*.csv")
    parser.add_argument("--latest", action="store_true", help="Analyze most recent CSV in SFSE Logs/Suit Protocol")
    parser.add_argument("--dir", type=Path, default=DEFAULT_DIR, help="Directory searched by --latest")
    parser.add_argument("--rot-thresh", type=float, default=8.0, help="Local rotation snap threshold in degrees")
    parser.add_argument("--pos-thresh", type=float, default=15.0, help="Position step threshold in mm")
    parser.add_argument("--window", type=int, default=6, help="Frames printed before/after each node transition")
    args = parser.parse_args()

    path = args.csv_path
    if path is None or args.latest:
        path = find_latest_csv(args.dir)
    if not path.is_file():
        print(f"File not found: {path}", file=sys.stderr)
        return 1
    analyze(path, args.rot_thresh, args.pos_thresh, args.window)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
