"""Crop an installed Starfield AF for local motion authoring, without retiming.

Uses CALUMI through the existing authoring wrapper. Outputs retain the source
coordinate system, including cinematic placement. This is an OSF motion clip:
facial preamble data and AFX quest actions are deliberately not exported.
Game-derived outputs belong in authoring/local or build, never release dist.
"""

from __future__ import annotations

import argparse
from bisect import bisect_right
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys

import numpy as np

from align_helmet_contact import Calumi


CHANNELS = {"rotationSequence": "Rotation", "translationSequence": "Translation",
            "scalarSequence": "Scalar"}


def sample(entries, frame, rotation=False):
    """Linear positions and shortest-path normalized linear quaternions."""
    index = bisect_right([e["frame"] for e in entries], frame)
    if index == 0:
        value = np.asarray(entries[0]["value"], dtype=float)
    elif index == len(entries):
        value = np.asarray(entries[-1]["value"], dtype=float)
    else:
        a, b = entries[index - 1:index + 1]
        u = (frame - a["frame"]) / (b["frame"] - a["frame"])
        x, y = np.asarray(a["value"], dtype=float), np.asarray(b["value"], dtype=float)
        if rotation and np.dot(x, y) < 0:
            y = -y
        value = x * (1 - u) + y * u
    if rotation:
        value = value / np.linalg.norm(value)
    if not np.isfinite(value).all():
        raise ValueError("non-finite animation sample")
    return value


def crop(source, start, end):
    result = []
    for block in source["animationBlocks"]:
        if block.get("prioritySequence"):
            raise ValueError("priority tracks require an explicit crop policy")
        out = {"boneName": block["boneName"], "boneIndex": block["boneIndex"]}
        for key in CHANNELS:
            entries = block[key]
            # Boundary keys preserve interpolation across a cut between sparse
            # source keys. Interior keys keep their original timing and values.
            frames = sorted({start, end} | {e["frame"] for e in entries
                                          if start < e["frame"] < end})
            out[key] = [{"frame": f - start,
                         "value": sample(entries, f, key == "rotationSequence").tolist()}
                        for f in frames] if entries else []
        result.append(out)
    return result


def encode(api, blocks, rig_path, bone_count, output):
    rig = api.require(api.dll.LoadSFBGSSkeletonRigFromFileC(str(rig_path), api.error))
    animation = api.require(api.dll.CreateAnimationC(output.stem.encode(), bone_count))
    try:
        for track in blocks:
            block = api.require(api.dll.CreateAnimBlockC(
                track["boneName"].encode(), track["boneIndex"], api.error))
            for key, kind in CHANNELS.items():
                for entry in track[key]:
                    value = entry["value"]
                    if kind == "Rotation":  # JSON is WXYZ; C ABI takes XYZW.
                        value = [*value[1:], value[0]]
                    elif kind == "Scalar":
                        value = [value]
                    pointer = api.require(getattr(api.dll, f"Create{kind}EntryC")(
                        entry["frame"], *value))
                    try:
                        api.require(getattr(api.dll, f"Add{kind}SqToAnimBlockC")(
                            block, pointer, 1, True))
                    finally:
                        getattr(api.dll, f"Delete{kind}EntryC")(pointer)
            api.require(api.dll.AddAnimBlockToAnimationC(animation, block, True, api.error))
        api.require(api.dll.SaveAnimationToSFBGSFormatDirectC(
            animation, str(output), rig, api.error))
    finally:
        api.dll.DeleteAnimationC(animation)
        api.dll.DeleteSkeletonRigC(rig)


def compare(source, decoded, start, end):
    """Check the exported motion against source at frames and half frames."""
    exported = {b["boneName"]: b for b in decoded["animationBlocks"]}
    maxima = {key: 0.0 for key in CHANNELS}
    for block in source["animationBlocks"]:
        for key in CHANNELS:
            if not block[key]:
                continue
            entries = exported[block["boneName"]][key]
            for frame in np.arange(start, end + 0.25, 0.5):
                rotation = key == "rotationSequence"
                a = sample(block[key], frame, rotation)
                b = sample(entries, frame - start, rotation)
                error = (np.degrees(2 * np.arccos(np.clip(abs(a @ b), 0, 1)))
                         if rotation else np.linalg.norm(a - b))
                maxima[key] = max(maxima[key], float(error))
    if (maxima["rotationSequence"] > 0.1 or maxima["translationSequence"] > 0.001
            or maxima["scalarSequence"] > 0.001):
        raise ValueError(f"crop changed the source motion beyond encoding tolerance: {maxima}")
    return {"maxRotationErrorDegrees": maxima["rotationSequence"],
            "maxTranslationErrorMeters": maxima["translationSequence"],
            "maxScaleError": maxima["scalarSequence"], "sampleStepFrames": 0.5}


def preview(blocks, rig_path, tools, frames, handoff, output):
    """A skeletal motion preview, not a helmet-mesh fit or live game test."""
    from PIL import Image, ImageDraw, ImageFont
    sys.path.insert(0, str(tools))
    from af_decode import decode_rig
    from af_retarget import qrot

    rig = decode_rig(str(rig_path))["bones"]
    rig_bytes = rig_path.read_bytes()
    tracks = {b["boneName"]: b for b in blocks}

    def transform(q, p):
        matrix = np.eye(4)
        matrix[:3, :3] = np.array([qrot(q, v) for v in np.eye(3)]).T
        matrix[:3, 3] = p
        return matrix

    binds = [transform(struct.unpack_from("<4f", rig_bytes, 80 + i * 96), b["pos"])
             for i, b in enumerate(rig)]

    def pose(frame):
        world = {}
        for i, bone in enumerate(rig):
            track = tracks.get(bone["name"])
            local = binds[i]
            if track:
                r = sample(track["rotationSequence"], frame, True) if track["rotationSequence"] else [1, 0, 0, 0]
                t = sample(track["translationSequence"], frame) if track["translationSequence"] else [0, 0, 0]
                local = local @ transform(r, t)
            world[bone["name"]] = (world[rig[bone["parent"]]["name"]] @ local
                                    if bone["parent"] >= 0 else local)
        return world

    initial = pose(0)
    origin = initial["COM"][:3, 3].copy()
    origin[2] = 0
    right = initial["R_Clavicle"][:3, 3] - initial["L_Clavicle"][:3, 3]
    right[2] = 0
    right /= np.linalg.norm(right)
    forward = np.cross([0, 0, 1], right)
    # Only the preview camera is recentered; the AF preserves cinematic placement.
    basis = np.array([right, forward, [0, 0, 1]])
    chains = ["C_Hips C_Spine C_Spine1 C_Spine2 C_Chest C_Neck C_Neck1 C_Head",
              "C_Chest L_Clavicle L_Biceps L_Forearm L_Wrist",
              "C_Chest R_Clavicle R_Biceps R_Forearm R_Wrist",
              "C_Hips L_Thigh L_Calf L_Foot L_Toe",
              "C_Hips R_Thigh R_Calf R_Foot R_Toe"]
    font = ImageFont.truetype("C:/Windows/Fonts/segoeui.ttf", 18)
    small = ImageFont.truetype("C:/Windows/Fonts/segoeui.ttf", 14)
    images = []
    for frame in range(0, frames, 2):
        world = pose(frame)
        points = {n: basis @ (m[:3, 3] - origin) for n, m in world.items()}
        image = Image.new("RGB", (850, 600), "#111820")
        draw = ImageDraw.Draw(image)
        draw.text((24, 12), output.stem.replace("_", " ").title(), font=font, fill="#f0f4fa")
        draw.text((24, 42), f"{frame / 30:.2f}s / {(frames - 1) / 30:.2f}s    frame {frame}    handoff {handoff}", font=small, fill="#a8b7c7")
        draw.text((24, 566), "Motion only | orange = helmet carrier | original speed | mesh fit not represented", font=small, fill="#a8b7c7")
        for view in range(2):
            center = 220 + view * 410
            def project(p):
                return center + p[view] * 210, 520 - p[2] * 210
            draw.text((center - 45, 77), "Front" if view == 0 else "Side", font=font, fill="#a8b7c7")
            draw.line((center-185, 520, center+185, 520), fill="#32414c", width=1)
            for chain in chains:
                names = chain.split()
                color = "#88cfee" if "L_Clavicle" in names else "#d2dbe5"
                draw.line([project(points[n]) for n in names], fill=color, width=6)
            hx, hy = project(points["C_Head"] + [0, 0, 0.06])
            draw.ellipse((hx-17, hy-25, hx+17, hy+18), outline="#d2dbe5", width=3)
            for name in ("L_Wrist", "R_Wrist"):
                x, y = project(points[name]); draw.ellipse((x-5,y-5,x+5,y+5), fill="#81d6c4")
            x, y = project(points["AnimObjectA"])
            draw.ellipse((x-9,y-9,x+9,y+9), outline="#ffb067", width=3)
        if frame >= handoff:
            draw.text((600, 42), "Helmet handoff passed", font=small, fill="#ffb067")
        images.append(image)
    images[0].save(output, save_all=True, append_images=images[1:],
                   duration=[70 if i % 3 != 1 else 60 for i in range(len(images))], loop=0)
    sheet = Image.new("RGB", (1700, 600), "#111820")
    for i, index in enumerate(np.linspace(0, len(images) - 1, 8).round().astype(int)):
        sheet.paste(images[index].resize((425, 300)), ((i % 4) * 425, (i // 4) * 300))
    sheet.save(output.with_suffix(".png"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--rig", type=Path, required=True)
    parser.add_argument("--calumi", type=Path, required=True)
    parser.add_argument("--importer", type=Path, required=True)
    parser.add_argument("--tools", type=Path, help="glb2af/tools, needed for --preview")
    parser.add_argument("--start", type=int, required=True, help="inclusive, zero-based, 30 fps")
    parser.add_argument("--end", type=int, required=True, help="inclusive, zero-based, 30 fps")
    parser.add_argument("--handoff", type=int, required=True, help="source AnimObjUnequip AFX frame")
    parser.add_argument("--preview", action="store_true")
    args = parser.parse_args()
    args.input, args.output, args.rig = (p.resolve() for p in (args.input, args.output, args.rig))
    data = args.input.read_bytes()
    version, bones, frames = struct.unpack_from("<3H", data, 40)
    if version != 5 or not 0 <= args.start <= args.handoff <= args.end < frames:
        parser.error("expected AF v5 and 0 <= start <= handoff <= end < source frame count")
    if args.start == args.end or args.input == args.output:
        parser.error("use a separate output and at least two frames")
    if args.preview and not args.tools:
        parser.error("--preview requires --tools")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    api = Calumi(args.calumi.resolve())
    source = api.decode(args.input, args.rig, args.output.with_suffix(".source.json"))
    blocks = crop(source, args.start, args.end)
    encode(api, blocks, args.rig, bones, args.output)
    exported = api.decode(args.output, args.rig, args.output.with_suffix(".decoded.json"))
    check = compare(source, exported, args.start, args.end)
    native = subprocess.run([str(args.importer.resolve()), str(args.output), str(args.rig)],
                            capture_output=True, text=True, check=True)
    args.output.with_suffix(".native-import.txt").write_text(native.stdout, encoding="utf-8")
    duration = (args.end - args.start) / 30
    match = re.search(r"ok: joints=(\d+) duration=([\d.]+)s tracks=(\d+)", native.stdout)
    if not match or abs(float(match[2]) - duration) > 0.001:
        raise ValueError("native importer returned an unexpected clip duration")
    report = {"source": str(args.input), "sourceSHA256": hashlib.sha256(data).hexdigest(),
              "rigSHA256": hashlib.sha256(args.rig.read_bytes()).hexdigest(),
              "sourceFramesInclusive": [args.start, args.end], "fps": 30,
              "frameCount": args.end - args.start + 1, "durationSeconds": duration,
              "helmetCarrier": "AnimObjectA", "sourceHandoffFrame": args.handoff,
              "handoffFrame": args.handoff - args.start,
              "handoffSeconds": (args.handoff - args.start) / 30,
              "output": str(args.output), "sha256": hashlib.sha256(args.output.read_bytes()).hexdigest(),
              "motionComparison": check,
              "nativeImporter": {"joints": int(match[1]), "tracks": int(match[3]), "passed": True},
              "placement": "Original cinematic placement retained; preview camera alone is recentered",
              "scope": "Local OSF motion candidate; no AFX actions or facial preamble; not integrated or game-tested"}
    args.output.with_suffix(".manifest.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    if args.preview:
        preview(exported["animationBlocks"], args.rig, args.tools.resolve(),
                report["frameCount"], report["handoffFrame"], args.output.with_suffix(".gif"))
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
