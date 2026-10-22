"""Align the Constellation hand prop to the worn shell at head contact.

Offline authoring only. Requires numpy, glb2af/tools, CALUMI.Animation.dll, and
the Starfield Blender extension's MeshConverter.py. No Blender scene is needed.
Private NIF/mesh inputs stay under local-assets; only the two AFs are shipped.
Write to a separate output directory, inspect the report, then copy the AFs.
"""

from __future__ import annotations

import argparse
import copy
import json
from pathlib import Path

import numpy as np

from asset_io import digest

from af_motion import Calumi, Skeleton, load_converter, tool_module
from rigid_math import quaternion, transform, rotation_error, smoothstep


CARRIER = "R_AnimObject1"
# Full alignment covers the visual swap and the existing two-frame overlap.
WINDOWS = {"helmet_head_to_held": (25, 27), "helmet_held_to_head": (56, 58)}
FADE_FRAMES = 12
SOURCE_HASHES = {
    "helmet_head_to_held": "ad7bf7e956e209f7ce7f2de8dcaef8f305b57660d3e680c81495a8f7fe93fff6",
    "helmet_held_to_head": "5983e174a4d47adb6fe5d4aa193ea441b820136957642ac3cff1b29a7f6f2757",
}



def fit_head_from_ground(assets, converter_path):
    converter = load_converter(converter_path)

    def load(stem):
        nif = json.loads(converter.ImportNifAsJson(str(assets / "nif" / f"{stem}.nif"), False, ""))
        geo = next(g for g in nif["geometries"] if g["mat_path"].endswith("Helmet02.mat"))
        mesh = converter.ImportMeshAsNumpy(str(
            assets / "geometries" / (geo["geo_mesh_lod"][0]["factory_path"] + ".mesh")))
        return geo, mesh

    _, ground = load("spacesuit_constellation_helmet_go")
    worn_geo, worn = load("spacesuit_constellation_helmet_m")
    head_index = worn_geo["bone_names"].index("C_Head")
    weights = np.sum(np.where(worn["bone_indices"] == head_index, worn["weights"], 0), axis=1)
    selected = weights > 0.999
    if ground["positions_raw"].shape != worn["positions_raw"].shape or selected.sum() < 100:
        raise ValueError("expected corresponding Constellation shell vertices")
    source = ground["positions_raw"][selected].astype(float)
    target = worn["positions_raw"][selected].astype(float)
    u, _, vt = np.linalg.svd((source - source.mean(0)).T @ (target - target.mean(0)))
    rotation = vt.T @ u.T
    if np.linalg.det(rotation) < 0:
        raise ValueError("shell correspondence would require a reflection")
    fit = np.eye(4)
    fit[:3, :3] = rotation
    fit[:3, 3] = target.mean(0) - rotation @ source.mean(0)
    residual = np.linalg.norm(source @ rotation.T + fit[:3, 3] - target, axis=1)
    if residual.max() > 0.0001:
        raise ValueError("shell geometry does not match the rigid head fit within 0.1 mm")
    skin = np.array(worn_geo["bone_infos"][head_index]["matrix"])
    return skin @ fit, {"vertices": int(selected.sum()), "maxFitErrorM": float(residual.max())}



def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tools", type=Path, required=True, help="glb2af/tools directory")
    parser.add_argument("--calumi", type=Path, required=True)
    parser.add_argument("--mesh-converter", type=Path, required=True, help="MeshConverter.py")
    parser.add_argument("--rig", type=Path, required=True)
    parser.add_argument("--input", type=Path, required=True, help="directory containing the two original AFs")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--assets", type=Path, default=Path(__file__).parent / "local-assets")
    args = parser.parse_args()
    if args.input.resolve() == args.output.resolve():
        parser.error("input and output directories must differ")
    Clip = tool_module("af_blocks", args.tools).Clip

    args.output.mkdir(parents=True, exist_ok=True)
    api = Calumi(args.calumi.resolve())
    rig_path = args.rig.resolve()
    skeleton = Skeleton.read(rig_path, args.tools)
    binds = skeleton.binds
    carrier_index = skeleton.index[CARRIER]
    parent_name = skeleton.bones[skeleton.bones[carrier_index]["parent"]]["name"]
    head_from_ground, report = fit_head_from_ground(args.assets.resolve(), args.mesh_converter.resolve())
    report["headFromGround"] = head_from_ground.tolist()
    report["clips"] = {}

    def world_poses(animation, frame):
        tracks = {b["boneName"]: b for b in animation["animationBlocks"]}
        return skeleton.pose(tracks, frame, dense=True)

    for name, (start, end) in WINDOWS.items():
        source = (args.input / f"{name}.af").resolve()
        if digest(source) != SOURCE_HASHES[name]:
            raise ValueError(f"{name}: expected the original contact clip; do not apply twice")
        original = Clip.read(source.read_bytes())
        animation = api.decode(source, rig_path, (args.output / f"{name}.source.json").resolve())
        track = copy.deepcopy(next(b for b in animation["animationBlocks"] if b["boneName"] == CARRIER))
        frames = original.frame_count
        worlds = [world_poses(animation, f) for f in range(frames)]
        corrections = {f: np.linalg.inv(worlds[f][CARRIER]) @ worlds[f]["C_Head"] @ head_from_ground
                       for f in range(start, end + 1)}
        for frame in range(max(0, start - FADE_FRAMES), min(frames, end + FADE_FRAMES + 1)):
            distance = max(start - frame, frame - end, 0)
            x = max(0.0, 1.0 - distance / FADE_FRAMES)
            weight = smoothstep(x)
            if weight == 0:
                continue
            correction = corrections[min(max(frame, start), end)]
            q = quaternion(correction)
            angle = np.arccos(np.clip(q[0], -1, 1))
            blended = np.array([1., 0., 0., 0.]) if angle < 1e-8 else np.concatenate((
                [np.cos(angle * weight)], q[1:] * np.sin(angle * weight) / np.sin(angle)))
            desired = worlds[frame][CARRIER] @ transform(blended, correction[:3, 3] * weight)
            local_track = np.linalg.inv(binds[carrier_index]) @ np.linalg.inv(worlds[frame][parent_name]) @ desired
            track["rotationSequence"][frame]["value"] = quaternion(local_track).tolist()
            track["translationSequence"][frame]["value"] = local_track[:3, 3].tolist()
        encoded_path = (args.output / f"{name}.carrier.af").resolve()
        api.encode_carrier(track, rig_path, len(skeleton.bones), encoded_path)
        replacement = Clip.read(encoded_path.read_bytes()).blocks[carrier_index]
        # Transport all other packed tracks losslessly. Keep carrier scale/priority too.
        replacement.frames[2:] = original.blocks[carrier_index].frames[2:]
        replacement.counts[4:] = original.blocks[carrier_index].counts[4:]
        replacement.payloads[4:] = original.blocks[carrier_index].payloads[4:]
        result = copy.deepcopy(original)
        result.blocks[carrier_index] = replacement
        output = (args.output / f"{name}.af").resolve()
        output.write_bytes(result.write())
        roundtrip = Clip.read(output.read_bytes())
        if roundtrip.frame_count != frames or any(a != b for i, (a, b) in enumerate(
                zip(original.blocks, roundtrip.blocks)) if i != carrier_index):
            raise ValueError("unrelated packed animation data changed")
        decoded = api.decode(output, rig_path, (args.output / f"{name}.corrected.json").resolve())
        max_outside_position = max_outside_rotation = 0.0
        for frame in range(frames):
            if start - FADE_FRAMES < frame < end + FADE_FRAMES:
                continue
            actual = world_poses(decoded, frame)[CARRIER]
            delta = np.linalg.inv(worlds[frame][CARRIER]) @ actual
            max_outside_position = max(max_outside_position, float(np.linalg.norm(delta[:3, 3])))
            max_outside_rotation = max(max_outside_rotation, rotation_error(delta))
        if max_outside_position > 0.0005 or max_outside_rotation > 0.1:
            raise ValueError("carrier motion outside contact changed beyond AF quantization tolerance")
        errors = []
        for frame in range(start, end + 1):
            actual = world_poses(decoded, frame)[CARRIER]
            target = worlds[frame]["C_Head"] @ head_from_ground
            delta = np.linalg.inv(target) @ actual
            position = float(np.linalg.norm(delta[:3, 3]))
            degrees = rotation_error(delta)
            if position > 0.001 or degrees > 0.1:
                raise ValueError(f"encoded contact exceeds 1 mm / 0.1 degrees: {frame}: {position}, {degrees}")
            errors.append({"frame": frame, "positionErrorM": position, "rotationErrorDegrees": degrees})
        report["clips"][name] = {
            "frames": frames, "contact": errors, "otherPackedTracksUnchanged": True,
            "outsideContactMaxPositionChangeM": max_outside_position,
            "outsideContactMaxRotationChangeDegrees": max_outside_rotation,
            "sourceSha256": SOURCE_HASHES[name],
            "outputSha256": digest(output),
        }
        print(name, report["clips"][name])
    (args.output / "alignment-report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
