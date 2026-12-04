"""Bake Suit Protocol's standing helmet route onto the stock first-person arm rig."""
import argparse
from pathlib import Path

import numpy as np

from af_motion import CALUMI, ROOT, TOOLS, Calumi, Skeleton, encode, frame_count, prepare_tracks
from bake_constellation_grip import bake
from grip_template import build_template
from refine_helmet_clearance import axis_rotation, solve_arms
from rigid_math import quaternion, rigid, rotation_error, smoothstep, transform


CLIPS = ROOT / "dist/OSF/SuitProtocol/Animations"
HAND_PROP = "R_AnimObject1"
FIRST_ROUTE_FRAME = 42  # The shell starts moving up on equip; the hands leave the collar on removal.


def blend(a, b, weight):
    qa, qb = quaternion(a), quaternion(b)
    if qa @ qb < 0:
        qb = -qb
    q = qa + weight * (qb - qa)
    return transform(q / np.linalg.norm(q), a[:3, 3] + weight * (b[:3, 3] - a[:3, 3]))


def tuck_under_chin(skeleton, world, weight):
    """Place the latch gesture below the eyes while the shell is seated."""
    for side in ("L", "R"):
        wrist = side + "_Wrist"
        height = world[wrist][2, 3] - world["C_Head"][2, 3]
        amount = weight * smoothstep((height + .44) / .18)
        if not amount:
            continue
        shift = np.eye(4)
        shift[:3, 3] = np.array([0., -.10, -.11]) * amount
        solved, _ = solve_arms(world, shift, sides=(side,))
        changed = {side + suffix for suffix in ("_Biceps", "_Forearm", "_Wrist")}
        for i in skeleton.order:
            bone = skeleton.bones[i]
            name = bone["name"]
            if bone["parent"] < 0 or name in changed or name == HAND_PROP:
                continue
            parent = skeleton.bones[bone["parent"]]["name"]
            if parent in changed:
                solved[name] = solved[parent] @ np.linalg.solve(world[parent], world[name])
                changed.add(name)
        world = solved
    return world


def sample_clip(api, source, target, path, rig, scratch, arm_names, contact):
    tracks = prepare_tracks(api.decode(path, rig, scratch / "decode.json")["animationBlocks"])
    rest = target.pose({}, 0)
    joints = []
    for name in arm_names:
        i = target.index[name]
        parent = target.bones[target.bones[i]["parent"]]["name"]
        joints.append((name, parent, target.binds[i]))
    frames = []
    for frame in range(frame_count(path)):
        world = source.pose(tracks, frame)
        # In third person Lin leans her whole body into the helmet. In first
        # person the eyes stay with the player. Rebase both arms and the shell
        # together so that the authored finger contacts survive the change.
        head_shift = rest["C_Head"][:3, 3] - world["C_Head"][:3, 3]
        view = np.eye(4)
        if contact:
            if contact == "equip":
                tuck = smoothstep((frame - 74) / 13) * smoothstep((150 - frame) / 18)
            else:
                tuck = smoothstep((frame - 14) / 14) * smoothstep((54 - frame) / 12)
            world = tuck_under_chin(source, world, tuck)
            lift = frame if contact == "equip" else 134 - frame
            arc = smoothstep((lift - 19) / 16) * smoothstep((71 - lift) / 11)
            left, right = (world[n][:3, 3] for n in ("L_Biceps", "R_Biceps"))
            pitch = axis_rotation(right - left, np.deg2rad(-20 * arc))
            view = rigid(pitch, right - pitch @ right)
        view[:3, 3] += head_shift
        pose = {}
        for name, parent, bind in joints:
            # The first-person rig orders joints differently and has no C_Hips.
            # Bake arm roots in target chest space, descendants in parent space.
            parent_world = view @ world[parent] if parent in arm_names else rest[parent]
            pose[name] = np.linalg.solve(bind, np.linalg.solve(parent_world, view @ world[name]))
        frames.append(pose)
    return frames


def join(first, second, crossfade):
    # The removal and stow clips share the transition frame.
    result = list(first)
    for index, frame in enumerate(second[1:], 1):
        if index < crossfade:
            weight = smoothstep(index / crossfade)
            frame = {n: blend(first[-1][n], m, weight) for n, m in frame.items()}
        result.append(frame)
    return result


def write_clip(api, target, rig, frames, path, scratch):
    blocks = []
    for name in frames[0]:
        rotations, positions = [], []
        for frame, pose in enumerate(frames):
            m = pose[name]
            q = quaternion(m)
            if rotations and q @ rotations[-1]["value"] < 0:
                q = -q
            rotations.append({"frame": frame, "value": q.tolist()})
            positions.append({"frame": frame, "value": m[:3, 3].tolist()})
        # Leave rigid bone lengths at bind unless a source channel moves them.
        position_keys = positions if any(np.linalg.norm(k["value"]) > 1e-6 for k in positions) else []
        blocks.append(dict(boneName=name, boneIndex=target.index[name], rotationSequence=rotations,
                           translationSequence=position_keys, scalarSequence=[]))
    path.parent.mkdir(parents=True, exist_ok=True)
    encode(api, blocks, rig, len(target.bones), path)
    decoded = prepare_tracks(api.decode(path, rig, scratch / "verify.json")["animationBlocks"])
    if frame_count(path) != len(frames) or set(decoded) != set(frames[0]):
        raise ValueError(f"Wrong frame count or target tracks in {path}")
    # Check the actual encoded wrist and shell transforms, including joins.
    markers = ("L_Wrist", "R_Wrist", "L_Thumb2", "R_Thumb2", "L_Index2", "R_Index2", HAND_PROP)
    for index, authored in enumerate(frames):
        actual = target.pose(decoded, index, names=markers)
        expected = {}
        for i in target.order:
            b = target.bones[i]
            local = target.binds[i] @ authored.get(b["name"], np.eye(4))
            expected[b["name"]] = expected[target.bones[b["parent"]]["name"]] @ local if b["parent"] >= 0 else local
        for name in markers:
            error = np.linalg.solve(expected[name], actual[name])
            if np.linalg.norm(error[:3, 3]) > .001 or rotation_error(error) > .12:
                raise ValueError(f"{path.name} frame {index}: packed {name} drift")


def build_motions(source_rig, target_rig, directory, scratch):
    source, target = Skeleton.read(source_rig), Skeleton.read(target_rig)
    api = Calumi(CALUMI)
    fitted = scratch / "constellation_removal.af"
    bake(argparse.Namespace(recipe=ROOT / "authoring/constellation-unequip-grip.json",
                            rig=source_rig, tools=TOOLS, calumi=CALUMI, output=fitted), scratch)
    # Only deforming arm chains and the carried helmet belong in the viewmodel.
    names = {"L_Clavicle", "R_Clavicle"}
    for i in target.order:
        b = target.bones[i]
        parent = target.bones[b["parent"]]["name"] if b["parent"] >= 0 else None
        is_hand_bone = b["name"] == HAND_PROP or "AnimObject" not in b["name"]
        if parent in names and b["name"] in source.index and is_hand_bone:
            names.add(b["name"])
    ordered_names = [b["name"] for b in target.bones if b["name"] in names]

    def read(path, contact=None):
        return sample_clip(api, source, target, path, source_rig, scratch, ordered_names, contact)
    seat = read(CLIPS / "helmet_held_to_head.af", "equip")
    lift = read(fitted, "remove")
    stow = read(CLIPS / "helmet_held_to_stow.af")
    if tuple(map(len, (seat, lift, stow))) != (165, 141, 25):
        raise ValueError("Third-person clip lengths have changed. Check the first-person handoff frames.")
    # The full equip route starts Lin's clip at frame 24, after the hip pickup.
    motions = {"on": seat[FIRST_ROUTE_FRAME - 24:], "off": join(lift[FIRST_ROUTE_FRAME:], stow, 5),
               "stop": [stow[-1]] * 8}
    for name, frames in motions.items():
        write_clip(api, target, target_rig, frames, directory / f"sp_constellation_{name}_1p.af", scratch)
    config = directory.parents[5] / "SFSE/Plugins/SuitProtocol"
    for motion, body in (("on", CLIPS / "helmet_held_to_head.af"), ("off", fitted)):
        build_template(api, source, target, source_rig, target_rig,
                       directory / f"sp_constellation_{motion}_1p.af", body,
                       config / f"first-person-{motion}.spg", scratch, FIRST_ROUTE_FRAME)
    return {name: len(frames) for name, frames in motions.items()}
