"""Bake the Constellation removal against the recorded grip calibration."""

import argparse
import copy
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory

import numpy as np

from af_motion import CALUMI, RIG, ROOT, TOOLS, Calumi, Skeleton, encode, prepare_tracks
from refine_helmet_clearance import ARM_BONES, axis_rotation, solve_arms, unit_axis
from rigid_math import quaternion, smoothstep
from short_af_channels import ShortClip
from articulate_helmet_grip import DIGITS, KEY_SIZE, hand_pose
from scipy.interpolate import PchipInterpolator


CARRIER = "R_AnimObject1"
ANIMATIONS = ROOT / "dist/OSF/SuitProtocol/Animations"


def fit_arm(world, side, hand, weight):
    def at(joint):
        return world[f"{side}_{joint}"][:3, 3]
    along = unit_axis((at("Index") + at("Pinky")) / 2 - at("Wrist"))
    width = at("Index") - at("Pinky")
    across = unit_axis(width - along * (width @ along))
    normal = unit_axis(np.cross(along, across))
    if normal @ (world["C_Head"][:3, 3] - at("Middle")) < 0:
        normal = -normal
    pivot = (at("Index2") + at("Middle2")) * 0.5
    rotation = (axis_rotation(along, np.deg2rad(hand["rollDegrees"]) * weight) @
                axis_rotation(across, np.deg2rad(hand["tiltDegrees"]) * weight))
    delta = np.eye(4)
    delta[:3, :3] = rotation
    delta[:3, 3] = pivot - rotation @ pivot + normal * hand["shiftTowardHelmetMm"] * .001 * weight
    corrected, _ = solve_arms(world, delta, (side,))
    return {name: corrected[name] for name in ARM_BONES if name.startswith(side + "_")}


def bake(args, temp):
    recipe = json.loads(args.recipe.read_text())
    source = (ANIMATIONS / "helmet_head_to_held.af").read_bytes()
    if hashlib.sha256(source).hexdigest() != recipe["sourceSHA256"]:
        raise ValueError("The source removal has changed. Recalibrate the grip against it.")
    clip = ShortClip.read(source)
    api = Calumi(args.calumi)
    sk = Skeleton.read(args.rig, args.tools)
    blocks = api.decode(ANIMATIONS / "helmet_head_to_held.af", args.rig, temp / "source.json")["animationBlocks"]
    tracks = prepare_tracks(blocks)
    by_name = {block["boneName"]: block for block in blocks}
    edited = {name: copy.deepcopy(by_name[name]) for name in (*ARM_BONES, CARRIER)}
    for block in edited.values():
        block["rotationSequence"] = []
    edited[CARRIER]["translationSequence"] = []
    start, full, release, end = recipe["blendFrames"]
    if not 0 <= start < full <= recipe["targetFrame"] <= release < end < clip.frame_count:
        raise ValueError("Grip blend window does not enclose the target frame")
    for frame in range(clip.frame_count):
        world = sk.pose(tracks, frame)
        weight = smoothstep((frame - start) / (full - start)) * smoothstep((end - frame) / (end - release))
        out = world.copy()
        if weight:
            for side in ("L", "R"):
                out.update(fit_arm(world, side, recipe["hands"][side], weight))
        for name in ARM_BONES:
            edited[name]["rotationSequence"].append({"frame": frame, "value": sk.local_rotation(name, out)})
        # Counter the right wrist change so the helmet follows the original trajectory.
        local = np.linalg.inv(sk.binds[sk.index[CARRIER]]) @ np.linalg.inv(out["R_Wrist"]) @ world[CARRIER]
        edited[CARRIER]["rotationSequence"].append({"frame": frame, "value": quaternion(local).tolist()})
        edited[CARRIER]["translationSequence"].append({"frame": frame, "value": local[:3, 3].tolist()})
    partial = temp / "private-tracks.af"
    encode(api, list(edited.values()), args.rig, len(sk.bones), partial)
    encoded = ShortClip.read(partial.read_bytes())
    for name in edited:
        index = sk.index[name]
        clip.bones[index].replace_pose(encoded.bones[index], translate=name == CARRIER)
    packed = clip.pack()
    if "surfaceContact" in recipe:
        packed = bake_surface_contact(recipe["surfaceContact"], packed, api, sk, args.rig, temp)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(packed)
    print(hashlib.sha256(args.output.read_bytes()).hexdigest(), args.output)


def bake_surface_contact(contact, source, api, sk, rig, temp):
    if hashlib.sha256(source).hexdigest() != contact["baseSHA256"]:
        raise ValueError("Surface grip keys were fitted to a different base grip")
    path = temp / "base-grip.af"
    path.write_bytes(source)
    clip = ShortClip.read(source)
    blocks = api.decode(path, rig, temp / "base-grip.json")["animationBlocks"]
    tracks = prepare_tracks(blocks)
    finger_bones = [f"{side}_{digit}{suffix}" for side in ("L", "R")
                    for digit in DIGITS for suffix in ("", "1")]
    names = {*ARM_BONES, *finger_bones, CARRIER}
    edits = {b["boneName"]: copy.deepcopy(b) for b in blocks if b["boneName"] in names}
    for block in edits.values():
        block["rotationSequence"] = []
    edits[CARRIER]["translationSequence"] = []
    keys = contact["keys"]
    frames = [key["frame"] for key in keys]
    curves = {}
    for side in ("L", "R"):
        values = np.array([key[side] for key in keys])
        if values.shape != (len(keys), KEY_SIZE) or np.any(values[[0, -1]]) or not np.isfinite(values).all():
            raise ValueError("Surface grip keys require finite wrist and finger channels and neutral endpoints")
        curves[side] = PchipInterpolator(frames, values, axis=0)
    clearance = contact.get("outwardClearanceMm", [])
    if clearance:
        distances = np.array([[k["L"], k["R"]] for k in clearance])
        if np.any(distances < 0) or np.any(distances[[0, -1]]) or not np.isfinite(distances).all():
            raise ValueError("Clearance keys require nonnegative distances and neutral endpoints")
        clearance_curve = PchipInterpolator([k["frame"] for k in clearance], distances, axis=0, extrapolate=False)
    for f in range(clip.frame_count):
        world = sk.pose(tracks, f)
        out = world.copy()
        if frames[0] < f < frames[-1]:
            for side_index, (side, curve) in enumerate(curves.items()):
                key = curve(f)
                if clearance and clearance[0]["frame"] <= f <= clearance[-1]["frame"]:
                    key[2] -= clearance_curve(f)[side_index]
                corrected, _ = hand_pose(world, side, key)
                out.update(corrected)
        for name in (*ARM_BONES, *finger_bones):
            edits[name]["rotationSequence"].append({"frame": f, "value": sk.local_rotation(name, out)})
        local = np.linalg.inv(sk.binds[sk.index[CARRIER]]) @ np.linalg.inv(out["R_Wrist"]) @ world[CARRIER]
        edits[CARRIER]["rotationSequence"].append({"frame": f, "value": quaternion(local).tolist()})
        edits[CARRIER]["translationSequence"].append({"frame": f, "value": local[:3, 3].tolist()})
    partial = temp / "surface-tracks.af"
    encode(api, list(edits.values()), rig, len(sk.bones), partial)
    encoded = ShortClip.read(partial.read_bytes())
    for name in names:
        i = sk.index[name]
        clip.bones[i].replace_pose(encoded.bones[i], translate=name == CARRIER)
    return clip.pack()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--recipe", type=Path, default=Path(__file__).with_name("constellation-unequip-grip.json"))
    parser.add_argument("--rig", type=Path, default=RIG)
    parser.add_argument("--tools", type=Path, default=TOOLS)
    parser.add_argument("--calumi", type=Path, default=CALUMI)
    parser.add_argument("--output", type=Path, default=ROOT / "build/constellation-grip/helmet_head_to_held_constellation.af")
    with TemporaryDirectory() as temp:
        bake(parser.parse_args(), Path(temp))
