"""Re-root the MQ101-derived helmet clips onto an identity Root without changing world poses.

Three third-person clips (helmet_head_to_held, helmet_held_to_head, helmet_held_to_head_heller)
inherited a baked cutscene Root offset/heading (~+150 deg / -134 deg) paired with an opposite
rotation on C_Spine and C_Hips. Under OSF Animation's upperBody mask (which leaves Root and COM
engine-driven and feathers C_Spine at 0.25), that ~145 deg local C_Spine yaw twists the actor's
entire upper body ~33-38 deg sideways whenever equip/unequip plays.

This tool moves the Root transform into COM (world translation, identity rotation) and into the
direct pelvis/spine/anim-object children so every bone's full-skeleton world pose stays unchanged
while C_Spine's local yaw drops to ~0 deg. Every bone from C_Spine1 upward (chest, neck, head,
arms, hands, fingers, R_AnimObject1) and every leg bone below C_Hips keeps its original packed AF
block bit-for-bit.
"""
from __future__ import annotations

import argparse
import copy
import json
import math
from pathlib import Path
import shutil
import subprocess

import numpy as np

from af_motion import (Calumi, ROOT, Skeleton, add_motion_arguments,
                       encode, prepare_tracks, tool_module)
from asset_io import digest
from rigid_math import quaternion, rotation_error, transform
from short_af_channels import ShortClip


CLIPS = (
    "helmet_head_to_held.af",
    "helmet_held_to_head.af",
    "helmet_held_to_head_heller.af",
)
COM_MOTION_CHILDREN = ("C_Spine", "C_Hips")
ANIM_OBJECTS = ("AnimObjectA", "AnimObjectB", "AnimObjectC", "AnimObjectD")
UPPER_BODY_WEIGHTS = {
    "C_Spine": 0.25,
    "C_Spine1": 0.50,
    "C_Spine2": 0.75,
    "C_Chest": 1.0,
    "C_Neck": 1.0,
    "C_Neck1": 1.0,
    "C_Neck_Twist": 1.0,
    "C_Head": 1.0,
}
WORLD_CHECK_BONES = (
    "C_Spine", "C_Spine1", "C_Spine2", "C_Chest", "C_Neck", "C_Head",
    "L_Clavicle", "L_Biceps", "L_Forearm", "L_Wrist",
    "R_Clavicle", "R_Biceps", "R_Forearm", "R_Wrist", "R_AnimObject1",
    "C_Hips", "L_Thigh", "R_Thigh", "L_Foot", "R_Foot",
)


def _continuous_quat(matrix, previous):
    q = quaternion(matrix)
    if previous is not None and float(np.dot(q, previous)) < 0.0:
        q = -q
    return q


def _nlerp_matrix(live, clip, weight):
    if weight <= 0.0:
        return live
    if weight >= 1.0:
        return clip
    ql = quaternion(live)
    qc = quaternion(clip)
    if float(np.dot(ql, qc)) < 0.0:
        qc = -qc
    q = ql * (1.0 - weight) + qc * weight
    q /= np.linalg.norm(q)
    t = live[:3, 3] * (1.0 - weight) + clip[:3, 3] * weight
    return transform(q, t)


def _simulate_upper_body_chest_yaw_deg(skeleton, tracks, rest_chest, frame):
    chain = ("Root", "COM", "C_Spine", "C_Spine1", "C_Spine2", "C_Chest")
    world = {}
    for name in chain:
        index = skeleton.index[name]
        bind = skeleton.binds[index]
        track = tracks.get(name)
        if track:
            q = track["rotationSequence"].sample(frame, True) if len(track["rotationSequence"]) else [1, 0, 0, 0]
            t = track["translationSequence"].sample(frame, False) if len(track["translationSequence"]) else [0, 0, 0]
            clip_local = bind @ transform(q, t)
        else:
            clip_local = bind
        local = _nlerp_matrix(bind, clip_local, UPPER_BODY_WEIGHTS.get(name, 0.0))
        parent = skeleton.bones[index]["parent"]
        world[name] = world[skeleton.bones[parent]["name"]] @ local if parent >= 0 else local
    delta = world["C_Chest"][:3, :3] @ rest_chest[:3, :3].T
    return math.degrees(math.atan2(delta[1, 0], delta[0, 0]))


def reroot_clip(filename, args, api, skeleton, rig_path, rest_world):
    Clip = tool_module("af_blocks", args.tools).Clip
    source_path = (args.input_dir / filename).resolve()
    source_bytes = source_path.read_bytes()
    source_sha = digest(source_path)
    original = Clip.read(source_bytes)

    decoded_src = api.decode(source_path, rig_path, args.output / f"{source_path.stem}.before.json")
    src_blocks = {b["boneName"]: b for b in decoded_src["animationBlocks"]}
    src_tracks = prepare_tracks(src_blocks)

    if len(src_tracks["COM"]["rotationSequence"]) != 0:
        raise ValueError(f"{filename}: expected COM to have no rotation keys before re-rooting")

    changed_names = ["Root", "COM", *[b for b in COM_MOTION_CHILDREN if b in src_blocks],
                     *[b for b in ANIM_OBJECTS if b in src_blocks]]
    edited = {}
    for name in changed_names:
        block = copy.deepcopy(src_blocks[name])
        block["rotationSequence"] = []
        block["translationSequence"] = []
        edited[name] = block

    com_bind_inv = np.linalg.inv(skeleton.binds[skeleton.index["COM"]])
    child_bind_inv = {name: np.linalg.inv(skeleton.binds[skeleton.index[name]]) for name in changed_names}
    prev_quat = {name: None for name in changed_names}

    for frame in range(original.frame_count):
        world = skeleton.pose(src_tracks, frame, names=tuple(changed_names))
        w_com_new = np.eye(4)
        w_com_new[:3, 3] = world["COM"][:3, 3]
        w_com_new_inv = np.linalg.inv(w_com_new)

        # Root -> identity track.
        edited["Root"]["rotationSequence"].append({"frame": frame, "value": [1.0, 0.0, 0.0, 0.0]})
        edited["Root"]["translationSequence"].append({"frame": frame, "value": [0.0, 0.0, 0.0]})

        # COM -> world translation, empty rotation sequence (exact identity).
        com_track = com_bind_inv @ w_com_new
        edited["COM"]["translationSequence"].append({"frame": frame, "value": com_track[:3, 3].tolist()})

        # COM children (C_Spine, C_Hips) -> preserve exact world transforms.
        for name in COM_MOTION_CHILDREN:
            if name not in edited:
                continue
            local_track = child_bind_inv[name] @ w_com_new_inv @ world[name]
            q = _continuous_quat(local_track, prev_quat[name])
            prev_quat[name] = q
            edited[name]["rotationSequence"].append({"frame": frame, "value": q.tolist()})
            edited[name]["translationSequence"].append({"frame": frame, "value": local_track[:3, 3].tolist()})

        # Root AnimObject children -> preserve exact world transforms under identity Root.
        for name in ANIM_OBJECTS:
            if name not in edited:
                continue
            local_track = child_bind_inv[name] @ world[name]
            q = _continuous_quat(local_track, prev_quat[name])
            prev_quat[name] = q
            edited[name]["rotationSequence"].append({"frame": frame, "value": q.tolist()})
            edited[name]["translationSequence"].append({"frame": frame, "value": local_track[:3, 3].tolist()})

    partial_path = args.output / f"{source_path.stem}.rerooted-tracks.af"
    encode(api, list(edited.values()), rig_path, len(skeleton.bones), partial_path)
    encoded = Clip.read(partial_path.read_bytes())

    result = copy.deepcopy(original)
    changed_indices = {skeleton.index[name] for name in changed_names}
    for index in changed_indices:
        block = copy.deepcopy(encoded.blocks[index])
        # Keep original scale/priority channels intact.
        block.counts[4:] = original.blocks[index].counts[4:]
        block.frames[2:] = original.blocks[index].frames[2:]
        block.payloads[4:] = original.blocks[index].payloads[4:]
        result.blocks[index] = block

    target_path = args.output / filename
    out_bytes = result.write()
    target_path.write_bytes(out_bytes)

    # Structural and lossless round-trip verification.
    packed = Clip.read(out_bytes)
    ShortClip.read(out_bytes)
    if packed.frame_count != original.frame_count or any(
            old != new for i, (old, new) in enumerate(zip(original.blocks, packed.blocks)) if i not in changed_indices):
        raise ValueError(f"{filename}: unrelated packed tracks or duration changed")

    decoded_dst = api.decode(target_path, rig_path, args.output / f"{source_path.stem}.after.json")
    dst_tracks = prepare_tracks(decoded_dst["animationBlocks"])

    max_root_rot = 0.0
    max_root_pos = 0.0
    max_int_world_pos = 0.0
    max_int_world_rot = 0.0
    max_half_world_pos = 0.0
    max_half_world_rot = 0.0
    max_head_carrier_pos = 0.0
    max_head_carrier_rot = 0.0
    before_chest_yaws = []
    after_chest_yaws = []

    check_bones = tuple(b for b in WORLD_CHECK_BONES if b in skeleton.index)
    for frame in np.arange(0.0, original.frame_count - 0.75, 0.5):
        w_before = skeleton.pose(src_tracks, frame, names=("Root", *check_bones))
        w_after = skeleton.pose(dst_tracks, frame, names=("Root", *check_bones))
        is_integer = abs(frame - round(frame)) < 1e-9

        root_delta = np.linalg.inv(skeleton.binds[0]) @ w_after["Root"]
        max_root_rot = max(max_root_rot, rotation_error(root_delta))
        max_root_pos = max(max_root_pos, float(np.linalg.norm(root_delta[:3, 3])))

        # Between integer frames where the original clip spun Root across a 1.2m lever arm,
        # linear interpolation of the re-rooted COM eliminates the arc sag rather than reproducing it.
        root_spinning = False
        if not is_integer:
            f0, f1 = int(math.floor(frame)), int(math.ceil(frame))
            r0 = skeleton.pose(src_tracks, f0, names=("Root",))["Root"]
            r1 = skeleton.pose(src_tracks, f1, names=("Root",))["Root"]
            root_spinning = rotation_error(np.linalg.inv(r0) @ r1) > 0.1

        for bone in check_bones:
            diff = np.linalg.inv(w_before[bone]) @ w_after[bone]
            dp = float(np.linalg.norm(diff[:3, 3]))
            dr = rotation_error(diff)
            if is_integer:
                max_int_world_pos = max(max_int_world_pos, dp)
                max_int_world_rot = max(max_int_world_rot, dr)
            elif not root_spinning:
                max_half_world_pos = max(max_half_world_pos, dp)
                max_half_world_rot = max(max_half_world_rot, dr)

        rel_before = np.linalg.inv(w_before["C_Head"]) @ w_before["R_AnimObject1"]
        rel_after = np.linalg.inv(w_after["C_Head"]) @ w_after["R_AnimObject1"]
        rel_diff = np.linalg.inv(rel_before) @ rel_after
        max_head_carrier_pos = max(max_head_carrier_pos, float(np.linalg.norm(rel_diff[:3, 3])))
        max_head_carrier_rot = max(max_head_carrier_rot, rotation_error(rel_diff))

        before_chest_yaws.append(_simulate_upper_body_chest_yaw_deg(skeleton, src_tracks, rest_world["C_Chest"], frame))
        after_chest_yaws.append(_simulate_upper_body_chest_yaw_deg(skeleton, dst_tracks, rest_world["C_Chest"], frame))

    if max_root_rot > 0.01 or max_root_pos > 1e-4:
        raise ValueError(f"{filename}: Root not identity after re-rooting ({max_root_rot} deg, {max_root_pos} m)")
    if max_int_world_pos > 0.0005 or max_int_world_rot > 0.10:
        raise ValueError(f"{filename}: integer-frame world pose drift exceeded tolerance ({max_int_world_pos} m, {max_int_world_rot} deg)")
    if max_half_world_pos > 0.0005 or max_half_world_rot > 0.10:
        raise ValueError(f"{filename}: steady-root half-frame world pose drift exceeded tolerance ({max_half_world_pos} m, {max_half_world_rot} deg)")
    if max_head_carrier_pos > 1e-6 or max_head_carrier_rot > 1e-4:
        raise ValueError(f"{filename}: C_Head<->R_AnimObject1 changed ({max_head_carrier_pos} m, {max_head_carrier_rot} deg)")
    if max(abs(y) for y in after_chest_yaws) > 8.0:
        raise ValueError(f"{filename}: upperBody chest yaw still excessive: [{min(after_chest_yaws):.2f}, {max(after_chest_yaws):.2f}]")

    imported = subprocess.run([str(args.importer), str(target_path), str(rig_path)],
                              capture_output=True, text=True, check=True)
    (args.output / f"{source_path.stem}.native-import.txt").write_text(imported.stdout)

    if args.stage:
        shutil.copy2(target_path, source_path)

    return {
        "sourceSHA256": source_sha,
        "outputSHA256": digest(target_path),
        "frameCount": original.frame_count,
        "tracksChanged": changed_names,
        "otherPackedTracksBitIdentical": True,
        "maxRootRotationErrorDeg": round(max_root_rot, 6),
        "maxRootPositionErrorM": round(max_root_pos, 6),
        "maxIntegerWorldPositionErrorM": round(max_int_world_pos, 6),
        "maxIntegerWorldRotationErrorDeg": round(max_int_world_rot, 6),
        "maxSteadyHalfFrameWorldPositionErrorM": round(max_half_world_pos, 6),
        "maxSteadyHalfFrameWorldRotationErrorDeg": round(max_half_world_rot, 6),
        "maxHeadToCarrierPositionErrorM": round(max_head_carrier_pos, 9),
        "maxHeadToCarrierRotationErrorDeg": round(max_head_carrier_rot, 9),
        "upperBodyChestYawBeforeDeg": [round(min(before_chest_yaws), 2), round(max(before_chest_yaws), 2)],
        "upperBodyChestYawAfterDeg": [round(min(after_chest_yaws), 2), round(max(after_chest_yaws), 2)],
        "nativeImporterPassed": True,
        "staged": bool(args.stage),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-dir", type=Path, default=ROOT / "dist/OSF/SuitProtocol/Animations")
    parser.add_argument("--output", type=Path, default=ROOT / "build/reroot-cutscene-clips")
    parser.add_argument("--stage", action="store_true", help="Copy verified re-rooted clips into --input-dir")
    add_motion_arguments(parser)
    args = parser.parse_args()
    args.output = args.output.resolve()
    args.output.mkdir(parents=True, exist_ok=True)
    rig_path = args.rig.resolve()
    skeleton = Skeleton.read(rig_path, args.tools)
    rest_world = skeleton.pose({}, 0)
    api = Calumi(args.calumi)

    report = {"clips": {}}
    for filename in CLIPS:
        report["clips"][filename] = reroot_clip(filename, args, api, skeleton, rig_path, rest_world)
    (args.output / "reroot-report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
