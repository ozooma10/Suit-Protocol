"""Fit pickup and release to one tucked rear-right hip placement.

Uses immutable pre-fit AFs from Git. Only three right-arm rotation tracks
change; carrier/fingers, translations, scales, priorities and timing survive
byte-for-byte. The reference pose applies the runtime rightArm mask over the
human rig's neutral body. Live torso poses still require in-game acceptance.
"""
from __future__ import annotations

import argparse
import copy
import hashlib
import json
import os
from pathlib import Path
import subprocess

import numpy as np

from af_motion import Calumi, ROOT, Skeleton, add_motion_arguments, encode, tool_module
from refine_helmet_clearance import swing, unit_axis as unit
from rigid_math import quaternion, rotation_error, smoothstep, transform

SOURCE_REF = "2c23b29"
SOURCES = {
    "helmet_held_to_stow": "e6204984453ba8c3a91f0eca7dcf305a5110ddb0491b80e44b8688920de6792e",
    "helmet_stow_to_held": "72452cd7e98cc9af2a9dc8d9affb1c5ec98f6aabb42453103fff9d1d978b20a9",
}
ARM = ("R_Biceps", "R_Forearm", "R_Wrist")
POSITION = [0.180, 0.085, -0.075]
ROTATION = [16.745165, -150.558502, -58.589766]


def placement():
    x, y, z = np.radians(ROTATION)
    sx, cx, sy, cy, sz, cz = np.sin(x), np.cos(x), np.sin(y), np.cos(y), np.sin(z), np.cos(z)
    result = np.eye(4)
    result[:3, :3] = [[cz*cy, cz*sy*sx-sz*cx, cz*sy*cx+sz*sx],
                      [sz*cy, sz*sy*sx+cz*cx, sz*sy*cx-cz*sx],
                      [-sy, cy*sx, cy*cx]]
    result[:3, 3] = POSITION
    return result


def weight(name, frame, last):
    # Release overlaps the persistent clone at F16..17; pickup attaches at F15.
    first, end = (15, 17) if name == "helmet_held_to_stow" else (14, 16)
    return smoothstep(frame / first) * smoothstep((last - frame) / (last - end))


def right_arm(world, delta):
    result = {name: matrix.copy() for name, matrix in world.items()}
    shoulder, elbow, wrist = (world[n][:3, 3] for n in ARM)
    target = delta @ world["R_Wrist"]
    distance = np.linalg.norm(target[:3, 3] - shoulder)
    a, b = np.linalg.norm(elbow - shoulder), np.linalg.norm(wrist - elbow)
    reach = float(distance / (a + b))
    if not abs(a-b)+1e-5 < distance < (a+b)*.995:
        raise ValueError(f"right arm target outside comfortable reach: {reach:.4f}")
    direction, old = unit(target[:3, 3]-shoulder), unit(wrist-shoulder)
    pole = elbow-shoulder-old*((elbow-shoulder) @ old)
    pole = unit(swing(old, direction) @ pole)
    along = (a*a-b*b+distance*distance)/(2*distance)
    new_elbow = shoulder+direction*along+pole*np.sqrt(max(0., a*a-along*along))
    result["R_Biceps"][:3, :3] = swing(elbow-shoulder, new_elbow-shoulder) @ world["R_Biceps"][:3, :3]
    result["R_Forearm"][:3, :3] = swing(wrist-elbow, target[:3, 3]-new_elbow) @ world["R_Forearm"][:3, :3]
    result["R_Forearm"][:3, 3] = new_elbow
    result["R_Wrist"] = target
    return result, reach


def corrected(world, amount, grip=None):
    source = world["R_Wrist"]
    if grip is None:
        grip = np.linalg.inv(world["R_AnimObject1"]) @ source
    target = world["C_Hips"] @ placement() @ grip
    a, b = quaternion(source), quaternion(target)
    if a @ b < 0:
        b = -b
    q = a*(1-amount) + b*amount
    blended = transform(q/np.linalg.norm(q), source[:3, 3]*(1-amount)+target[:3, 3]*amount)
    return blended @ np.linalg.inv(source)


def build(name, out, api, sk, rig, tools, importer):
    Clip = tool_module("af_blocks", tools).Clip
    source = subprocess.run(["git", "show", f"{SOURCE_REF}:dist/OSF/SuitProtocol/Animations/{name}.af"],
                            cwd=ROOT, capture_output=True, check=True).stdout
    if hashlib.sha256(source).hexdigest() != SOURCES[name]:
        raise ValueError("source AF hash mismatch")
    before = out / "before" / f"{name}.af"
    before.write_bytes(source)
    decoded = api.decode(before, rig, out / f"{name}.source.json")
    # Other runtime mask channels are independent of this carrier hierarchy.
    tracks = {b["boneName"]: b for b in decoded["animationBlocks"] if b["boneName"].startswith("R_")}
    original = Clip.read(source)
    last = original.frame_count-1
    contact = sk.pose(tracks, 17 if name == "helmet_held_to_stow" else 15)
    contact_grip = np.linalg.inv(contact["R_AnimObject1"]) @ contact["R_Wrist"]

    def correction_at(world, frame):
        # The hidden carrier jumps to the authored grip at pickup F15. Guide
        # the approaching hand with that grip, not the invisible carrier.
        hidden = frame < 15 if name == "helmet_stow_to_held" else frame > 17
        return corrected(world, weight(name, frame, last), contact_grip if hidden else None)

    edited = {n: copy.deepcopy(tracks[n]) for n in ARM}
    for track in edited.values():
        track["rotationSequence"] = []
    reach = 0.
    for frame in range(original.frame_count):
        world = sk.pose(tracks, frame)
        amount = weight(name, frame, last)
        adjusted = world
        if amount:
            adjusted, ratio = right_arm(world, correction_at(world, frame))
            reach = max(reach, ratio)
        for bone in ARM:
            edited[bone]["rotationSequence"].append({"frame": frame, "value": sk.local_rotation(bone, adjusted)})
    intermediate = out / f"{name}.arms.af"
    encode(api, list(edited.values()), rig, len(sk.bones), intermediate)
    packed = Clip.read(intermediate.read_bytes())
    result = copy.deepcopy(original)
    indices = {sk.index[n] for n in ARM}
    for i in indices:
        block = copy.deepcopy(packed.blocks[i])
        block.counts[2:] = original.blocks[i].counts[2:]
        block.frames[1:] = original.blocks[i].frames[1:]
        block.payloads[2:] = original.blocks[i].payloads[2:]
        result.blocks[i] = block
    target = out / f"{name}.af"
    target.write_bytes(result.write())
    roundtrip = Clip.read(target.read_bytes())
    if roundtrip.frame_count != original.frame_count or any(
            a != b for i, (a, b) in enumerate(zip(original.blocks, roundtrip.blocks)) if i not in indices):
        raise ValueError("unrelated tracks or duration changed")
    for i in indices:
        a, b = original.blocks[i], roundtrip.blocks[i]
        if (a.counts[2:], a.frames[1:], a.payloads[2:]) != (b.counts[2:], b.frames[1:], b.payloads[2:]):
            raise ValueError("non-rotation arm channels changed")
    decoded = api.decode(target, rig, out / f"{name}.decoded.json")
    after = {b["boneName"]: b for b in decoded["animationBlocks"] if b["boneName"].startswith("R_")}
    errors = dict(trajectoryM=0., trajectoryDegrees=0., gripM=0., gripDegrees=0., contactM=0., contactDegrees=0.)
    for frame in range(last+1):
        old, new = sk.pose(tracks, frame), sk.pose(after, frame)
        expected = correction_at(old, frame) @ old["R_AnimObject1"]
        delta = np.linalg.inv(expected) @ new["R_AnimObject1"]
        errors["trajectoryM"] = max(errors["trajectoryM"], float(np.linalg.norm(delta[:3, 3])))
        errors["trajectoryDegrees"] = max(errors["trajectoryDegrees"], rotation_error(delta))
        old_grip = np.linalg.inv(old["R_AnimObject1"]) @ old["R_Wrist"]
        new_grip = np.linalg.inv(new["R_AnimObject1"]) @ new["R_Wrist"]
        delta = np.linalg.inv(old_grip) @ new_grip
        errors["gripM"] = max(errors["gripM"], float(np.linalg.norm(delta[:3, 3])))
        errors["gripDegrees"] = max(errors["gripDegrees"], rotation_error(delta))
        visible_contact = 15 <= frame <= 16 if name == "helmet_stow_to_held" else 15 <= frame <= 17
        if frame == int(frame) and visible_contact and weight(name, frame, last) == 1.:
            delta = np.linalg.inv(new["C_Hips"] @ placement()) @ new["R_AnimObject1"]
            errors["contactM"] = max(errors["contactM"], float(np.linalg.norm(delta[:3, 3])))
            errors["contactDegrees"] = max(errors["contactDegrees"], rotation_error(delta))
    # Validate every encoded key, including the exact attach/release cues.
    # Runtime interpolation between the 30 Hz keys needs visual acceptance;
    # it is not the same curve as solving a fresh IK pose at fractional frames.
    limits = dict(trajectoryM=.001, trajectoryDegrees=.1, gripM=.001,
                  gripDegrees=.1, contactM=.001, contactDegrees=.1)
    if any(v > limits[k] for k, v in errors.items()):
        raise ValueError(f"encoded motion outside tolerance: {errors}")
    imported =subprocess.run([str(importer), str(target), str(rig)], capture_output=True, text=True, check=True)
    (out / f"{name}.native-import.txt").write_text(imported.stdout)
    return dict(sourceSHA256=SOURCES[name], outputSHA256=hashlib.sha256(target.read_bytes()).hexdigest(),
                frameCount=original.frame_count, maxArmReachRatio=reach, errors=errors,
                unchangedOtherPackedTracks=True, nativeImporterPassed=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "build/helmet-hip-placement")
    add_motion_arguments(parser)
    # This fit's reference pose was authored against the neutral human rig.
    parser.set_defaults(rig=Path(os.environ.get("SUIT_AF_RIG", ROOT / "authoring/local/human_skeleton.rig")))
    args = parser.parse_args()
    out = args.output.resolve()
    (out / "before").mkdir(parents=True, exist_ok=True)
    rig = args.rig.resolve()
    sk, api = Skeleton.read(rig, args.tools), Calumi(args.calumi.resolve())
    report = dict(sourceCommit=SOURCE_REF, position=POSITION, rotation=ROTATION,
                  reference="rightArm over neutral human rig", visualAcceptance="pending in-game",
                  clips={name: build(name, out, api, sk, rig, args.tools, args.importer.resolve())
                         for name in SOURCES})
    (out / "fit-report.json").write_text(json.dumps(report, indent=2)+"\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
