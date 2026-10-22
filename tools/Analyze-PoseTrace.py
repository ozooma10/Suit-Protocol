"""Decode the private OSF Animation rotation-snap diagnostic; no game access.

Usage: python tools/Analyze-PoseTrace.py <pose-*.bin> [--output report.json]
The companion JSON identifies the binary schema, capture limit and dropped samples.
Input means the rig contents at the compose hook, not necessarily a fresh vanilla pose.
"""

import argparse
import collections
import ctypes as ct
import json
import math
from pathlib import Path


class Joint(ct.LittleEndianStructure):
    _pack_ = 1
    _fields_ = [(name, ct.c_uint16) for name in ("joint", "rig", "parent", "binding")]
    _fields_ += [("flags", ct.c_uint32), ("weight", ct.c_float)]
    _fields_ += [(name, ct.c_float * 16) for name in ("input", "previousBase", "usedBase", "authored", "output")]


class Record(ct.LittleEndianStructure):
    _pack_ = 1
    _fields_ = [(name, ct.c_uint64) for name in (
        "sequence", "microseconds", "graph", "model", "buffer", "playback", "engineRevision",
        "bindingRevision", "baseBefore", "baseAfter")]
    _fields_ += [(name, ct.c_uint32) for name in (
        "actor", "stage", "mask", "phase", "status", "capture", "probeIndex", "flags", "rigCount")]
    _fields_ += [(name, ct.c_float) for name in ("clipTime", "transitionWeight", "poseWeight", "referenceHeading")]
    _fields_ += [("clip", ct.c_char * 160), ("root", ct.c_float * 16), ("joints", Joint * 9)]


NAMES = ("root", "com", "c_hips", "c_waist", "c_spine", "c_spine1", "c_spine2", "c_chest", "c_head")
CAPTURE = ("not-reached", "same-revision", "binding-carry", "probe-gated", "captured", "unavailable")


def basis(matrix):
    # Convert the byte-identical Ozz column / Ni row layout to a conventional 3x3.
    columns = [[float(matrix[c * 4 + r]) for r in range(3)] for c in range(3)]
    for col in columns:
        length = math.sqrt(sum(x * x for x in col))
        if not math.isfinite(length) or length < 1e-8:
            return None
        col[:] = [x / length for x in col]
    return [[columns[c][r] for c in range(3)] for r in range(3)]


def multiply(a, b):
    return [[sum(a[r][k] * b[k][c] for k in range(3)) for c in range(3)] for r in range(3)]


def angle(a, b):
    if a is None or b is None:
        return None
    trace = sum(a[r][c] * b[r][c] for r in range(3) for c in range(3))
    return math.degrees(math.acos(max(-1.0, min(1.0, (trace - 1.0) * 0.5))))


def world_chest(record, channel):
    """Return None when the trace does not contain the entire parent chain."""
    if not record.flags & 32:
        return None
    required = 1 if channel == "input" else 8
    by_index = {joint.joint: joint for joint in record.joints if joint.flags & required}
    joint = record.joints[7]
    if not joint.flags & required:
        return None
    chain, visited = [], set()
    while True:
        if joint.joint in visited:
            return None
        visited.add(joint.joint)
        rotation = basis(getattr(joint, channel))
        if rotation is None:
            return None
        chain.append(rotation)
        if joint.parent == 65535:
            break
        joint = by_index.get(joint.parent)
        if joint is None:
            return None
    result = basis(record.root)
    if result is None:
        return None
    for rotation in reversed(chain):
        result = multiply(result, rotation)
    return result


def analyze(path):
    meta = json.loads(path.with_suffix(".json").read_text(encoding="utf-8"))
    size = ct.sizeof(Record)
    if meta.get("schema") != 1 or meta.get("recordBytes") != size or size != 3380:
        raise ValueError("Unsupported trace schema or record size")
    counts, masks = collections.Counter(), collections.Counter()
    events, gaps = [], []
    previous = None
    samples = 0
    with path.open("rb") as stream:
        while data := stream.read(size):
            if len(data) != size:
                # A live writer can expose an incomplete final record. Never decode it.
                trailing = len(data)
                break
            trailing = 0
            record = Record.from_buffer_copy(data)
            samples += 1
            counts[CAPTURE[record.capture] if record.capture < len(CAPTURE) else str(record.capture)] += 1
            masks[str(record.mask)] += 1
            if previous and record.sequence != previous.sequence + 1:
                gaps.append([previous.sequence, record.sequence])
            same_pose = previous and record.graph == previous.graph and record.playback == previous.playback
            contiguous = same_pose and record.sequence == previous.sequence + 1 and record.status == previous.status == 2
            if contiguous and record.mask == previous.mask == 1 and record.bindingRevision == previous.bindingRevision:
                root_delta = angle(basis(previous.root), basis(record.root)) if record.flags & previous.flags & 32 else None
                deltas = {}
                for name, old, new in zip(NAMES, previous.joints, record.joints):
                    if old.flags & new.flags & 8:
                        deltas[name] = {
                            "input": angle(basis(old.input), basis(new.input)),
                            "output": angle(basis(old.output), basis(new.output)),
                            "input_vs_used_base": angle(basis(new.input), basis(new.usedBase)) if new.flags & 16 else None,
                            "matches_previous_stamp": bool(new.flags & 32),
                        }
                world_input = angle(world_chest(previous, "input"), world_chest(record, "input"))
                world_output = angle(world_chest(previous, "output"), world_chest(record, "output"))
                score = max([root_delta or 0, world_output or 0] + [d["output"] or 0 for d in deltas.values()])
                if score >= 8:
                    events.append({
                        "sequence": record.sequence, "seconds_since_plugin_load": record.microseconds / 1e6,
                        "delta_ms": (record.microseconds - previous.microseconds) / 1000,
                        "clip": bytes(record.clip).decode("utf-8", "replace"), "clip_time": record.clipTime,
                        "capture": CAPTURE[record.capture], "phase": record.phase, "weight": record.transitionWeight,
                        "engine_revision": record.engineRevision, "base_before": record.baseBefore, "base_after": record.baseAfter,
                        "flags": record.flags, "probe_index": record.probeIndex,
                        "root_delta_degrees": root_delta, "world_chest_input_delta_degrees": world_input,
                        "world_chest_output_delta_degrees": world_output,
                        "max_rotation_delta_degrees": score, "joints": deltas,
                    })
            previous = record
    return {
        "trace": str(path.resolve()), "metadata": meta, "records_decoded": samples,
        "trailing_bytes_ignored": locals().get("trailing", 0), "sequence_gaps": gaps,
        "capture_counts": dict(counts), "mask_counts": dict(masks),
        "interpretation": "Thresholds flag candidates, not proven visual snaps. Input may still contain OSF output. Multiple records can belong to one rendered frame. World chest is null if ancestry is incomplete.",
        "rotation_candidates": events,
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    result = analyze(args.trace)
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(f"Decoded {result['records_decoded']} samples; {len(result['sequence_gaps'])} sequence gaps; "
          f"{len(result['rotation_candidates'])} rotation candidates.")
    print("Base capture:", result["capture_counts"])
    for candidate in sorted(result["rotation_candidates"], key=lambda e: e["max_rotation_delta_degrees"], reverse=True)[:12]:
        print(f"  sample {candidate['sequence']} at {candidate['seconds_since_plugin_load']:.3f}s: "
              f"max {candidate['max_rotation_delta_degrees']:.1f} deg; {candidate['capture']}; "
              f"clip time {candidate['clip_time']:.3f}s")
