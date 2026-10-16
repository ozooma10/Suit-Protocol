"""Raise and tilt the accepted Lin helmet transit, with length-preserving arm IK.

Uses the accepted clips from Git as immutable inputs, not the edited dist files.
Only the six arm rotation tracks change; the carrier, fingers, translations,
head/body, and duration retain their original packed data. Endpoint arm poses
are preserved within AF quantization tolerance.
Outputs and numeric/mesh-preview evidence stay in build until explicitly copied.
"""
from __future__ import annotations

import argparse
import copy
import hashlib
import importlib.util
import json
from pathlib import Path
import struct
import subprocess

import numpy as np

from align_helmet_contact import Calumi, quaternion
from clip_native_animation import encode, sample
from prepare_mq101_preview import ROOT, TOOLS, decode_rig, transform
from af_blocks import Clip

SOURCE_REF = "0f6d544"
SOURCES = {
    "helmet_held_to_head": "bb58e745b01b8807ea9b1ec7c15705f6d982dcf4c360d50f9eff9866d07e8551",
    "helmet_head_to_held": "02d7e3722eb5ffe2487b492a21a26b90cf3556b598f4bab017a4263ea3ffd34f",
}
ARM_BONES = tuple(f"{side}_{joint}" for side in ("L", "R")
                  for joint in ("Biceps", "Forearm", "Wrist"))
LIFT_M = 0.080
FORWARD_M = 0.015
TILT_DEGREES = 18.0
# Source-ground shell bbox center (Constellation Helmet02 mesh), metres.
PIVOT = np.array([-0.0010663, 0.0089289, 0.1433760, 1.0])
EQUIP_HAIR_HIDE = 65
REMOVAL_HAIR_RELEASE = 134 - EQUIP_HAIR_HIDE


def smoothstep(x):
    x = float(np.clip(x, 0, 1))
    return x * x * (3 - 2 * x)


def weight(equip_frame):
    return smoothstep((equip_frame - 24) / 18) * smoothstep((71 - equip_frame) / 11)


def unit(v):
    length = np.linalg.norm(v)
    if length < 1e-8:
        raise ValueError("degenerate IK axis")
    return v / length


def axis_rotation(axis, angle):
    x, y, z = unit(axis)
    cross = np.array([[0, -z, y], [z, 0, -x], [-y, x, 0]])
    return np.eye(3) + np.sin(angle) * cross + (1 - np.cos(angle)) * (cross @ cross)


def swing(a, b):
    a, b = unit(a), unit(b)
    cosine = float(np.clip(a @ b, -1, 1))
    if cosine > 1 - 1e-12:
        return np.eye(3)
    if cosine < -1 + 1e-8:
        raise ValueError("arm direction would flip")
    return axis_rotation(np.cross(a, b), np.arccos(cosine))


class Skeleton:
    def __init__(self, path):
        self.bones = decode_rig(str(path))["bones"]
        self.index = {b["name"]: i for i, b in enumerate(self.bones)}
        data = path.read_bytes()
        self.binds = [transform(struct.unpack_from("<4f", data, 80 + i * 96), b["pos"])
                      for i, b in enumerate(self.bones)]

    def pose(self, tracks, frame):
        world = {}
        for i, bone in enumerate(self.bones):
            track = tracks.get(bone["name"])
            local = self.binds[i]
            if track:
                local = local @ transform(
                    sample(track["rotationSequence"], frame, True) if track["rotationSequence"] else [1, 0, 0, 0],
                    sample(track["translationSequence"], frame) if track["translationSequence"] else [0, 0, 0])
            world[bone["name"]] = (world[self.bones[bone["parent"]]["name"]] @ local
                                    if bone["parent"] >= 0 else local)
        return world

    def local_rotation(self, name, world):
        index = self.index[name]
        parent = self.bones[self.bones[index]["parent"]]["name"]
        local = np.linalg.inv(self.binds[index]) @ np.linalg.inv(world[parent]) @ world[name]
        return quaternion(local).tolist()


def correction(world, equip_frame):
    amount = weight(equip_frame)
    up = np.array([0., 0., 1.])
    right = world["R_Clavicle"][:3, 3] - world["L_Clavicle"][:3, 3]
    right[2] = 0
    right = unit(right)
    forward = np.cross(right, up)
    rotation = axis_rotation(right, np.radians(TILT_DEGREES * amount))
    pivot = (world["R_AnimObject1"] @ PIVOT)[:3]
    result = np.eye(4)
    result[:3, :3] = rotation
    result[:3, 3] = pivot + amount * (LIFT_M * up + FORWARD_M * forward) - rotation @ pivot
    return result


def solve_arms(world, delta):
    """Rigidly move both wrist/grip frames; solve elbows without stretching."""
    result = {name: matrix.copy() for name, matrix in world.items()}
    reach = 0.
    for side in ("L", "R"):
        upper, lower, hand = (f"{side}_{s}" for s in ("Biceps", "Forearm", "Wrist"))
        shoulder, elbow, wrist = (world[n][:3, 3] for n in (upper, lower, hand))
        target = delta @ world[hand]
        distance = np.linalg.norm(target[:3, 3] - shoulder)
        length_a, length_b = np.linalg.norm(elbow - shoulder), np.linalg.norm(wrist - elbow)
        reach = max(reach, float(distance / (length_a + length_b)))
        if not abs(length_a - length_b) + 1e-5 < distance < (length_a + length_b) * .995:
            raise ValueError(f"{side} target outside comfortable arm reach: {reach:.4f}")
        direction = unit(target[:3, 3] - shoulder)
        old_direction = unit(wrist - shoulder)
        pole = elbow - shoulder - old_direction * ((elbow - shoulder) @ old_direction)
        pole = unit(swing(old_direction, direction) @ pole)
        along = (length_a**2 - length_b**2 + distance**2) / (2 * distance)
        height = np.sqrt(max(0., length_a**2 - along**2))
        new_elbow = shoulder + direction * along + pole * height
        result[upper][:3, :3] = swing(elbow - shoulder, new_elbow - shoulder) @ world[upper][:3, :3]
        result[lower][:3, :3] = swing(wrist - elbow, target[:3, 3] - new_elbow) @ world[lower][:3, :3]
        result[lower][:3, 3] = new_elbow
        result[hand] = target
    return result, reach


def rotation_error(matrix):
    return float(np.degrees(2 * np.arccos(np.clip(abs(quaternion(matrix)[0]), 0, 1))))


def build_clip(name, args, api, skeleton, rig_path, fit):
    input_path = args.output / "before" / f"{name}.af"
    source_bytes = subprocess.run(["git", "show", f"{SOURCE_REF}:dist/OSF/SuitProtocol/Animations/{name}.af"],
                                  cwd=ROOT, capture_output=True, check=True).stdout
    if hashlib.sha256(source_bytes).hexdigest() != SOURCES[name]:
        raise ValueError("accepted source hash mismatch")
    input_path.write_bytes(source_bytes)
    source = api.decode(input_path, rig_path, args.output / f"{name}.source.json")
    tracks = {b["boneName"]: b for b in source["animationBlocks"]}
    original = Clip.read(source_bytes)
    edited = {bone: copy.deepcopy(tracks[bone]) for bone in ARM_BONES}
    for block in edited.values():
        block["rotationSequence"] = []
    maximum_reach = 0.
    for frame in range(original.frame_count):
        equip_frame = frame if name == "helmet_held_to_head" else 134 - frame
        world = skeleton.pose(tracks, frame)
        if weight(equip_frame) > 0:
            adjusted, reach = solve_arms(world, correction(world, equip_frame))
            maximum_reach = max(maximum_reach, reach)
        else:
            adjusted = world
        for bone in ARM_BONES:
            edited[bone]["rotationSequence"].append({
                "frame": frame, "value": skeleton.local_rotation(bone, adjusted)})
    encoded_path = args.output / f"{name}.arms.af"
    encode(api, list(edited.values()), rig_path, len(skeleton.bones), encoded_path)
    encoded = Clip.read(encoded_path.read_bytes())
    result = copy.deepcopy(original)
    indices = {skeleton.index[n] for n in ARM_BONES}
    for index in indices:
        block = copy.deepcopy(encoded.blocks[index])
        # Rotation only. Preserve every original translation/scale/priority key.
        block.counts[2:] = original.blocks[index].counts[2:]
        block.frames[1:] = original.blocks[index].frames[1:]
        block.payloads[2:] = original.blocks[index].payloads[2:]
        result.blocks[index] = block
    target = args.output / f"{name}.af"
    target.write_bytes(result.write())
    packed = Clip.read(target.read_bytes())
    if packed.frame_count != original.frame_count or any(
            old != new for i, (old, new) in enumerate(zip(original.blocks, packed.blocks)) if i not in indices):
        raise ValueError("unrelated packed tracks or duration changed")
    for index in indices:
        old, new = original.blocks[index], packed.blocks[index]
        if old.counts[2:] != new.counts[2:] or old.frames[1:] != new.frames[1:] or old.payloads[2:] != new.payloads[2:]:
            raise ValueError("arm translation, scale, or priority changed")
    decoded = api.decode(target, rig_path, args.output / f"{name}.decoded.json")
    actual_tracks = {b["boneName"]: b for b in decoded["animationBlocks"]}
    errors = dict(helmetPositionM=0., helmetRotationDegrees=0.,
                  gripPositionM=0., gripRotationDegrees=0., seatedPositionM=0., seatedRotationDegrees=0.)
    for frame in np.arange(0, original.frame_count - .75, .5):
        before, after = skeleton.pose(tracks, frame), skeleton.pose(actual_tracks, frame)
        equip_frame = frame if name == "helmet_held_to_head" else 134 - frame
        delta = correction(before, equip_frame)
        difference = np.linalg.inv(delta @ before["R_AnimObject1"]) @ after["R_AnimObject1"]
        errors["helmetPositionM"] = max(errors["helmetPositionM"], float(np.linalg.norm(difference[:3, 3])))
        errors["helmetRotationDegrees"] = max(errors["helmetRotationDegrees"], rotation_error(difference))
        for side in ("L", "R"):
            grip_before = np.linalg.inv(before["R_AnimObject1"]) @ before[f"{side}_Wrist"]
            grip_after = np.linalg.inv(after["R_AnimObject1"]) @ after[f"{side}_Wrist"]
            grip_delta = np.linalg.inv(grip_before) @ grip_after
            errors["gripPositionM"] = max(errors["gripPositionM"], float(np.linalg.norm(grip_delta[:3, 3])))
            errors["gripRotationDegrees"] = max(errors["gripRotationDegrees"], rotation_error(grip_delta))
        # The hand prop is only visible while seated at these handoff marks.
        # Later equip adjustment / earlier removal reach uses the native helmet.
        seated_visible = (71 <= frame <= 73 if name == "helmet_held_to_head" else 62 <= frame <= 63)
        if seated_visible:
            seated = np.linalg.inv(after["C_Head"] @ fit) @ after["R_AnimObject1"]
            errors["seatedPositionM"] = max(errors["seatedPositionM"], float(np.linalg.norm(seated[:3, 3])))
            errors["seatedRotationDegrees"] = max(errors["seatedRotationDegrees"], rotation_error(seated))
    if (errors["helmetPositionM"] > .002 or errors["helmetRotationDegrees"] > .3 or
            errors["gripPositionM"] > .002 or errors["gripRotationDegrees"] > .3 or
            errors["seatedPositionM"] > .001 or errors["seatedRotationDegrees"] > .15):
        raise ValueError(f"encoded fit/grip tolerance failed: {errors}")
    importer = Path(r"C:\Modding\Starfield\OSF Animation\build\windows\x64\releasedbg\osf-af-import-test.exe")
    imported = subprocess.run([str(importer), str(target), str(rig_path)],
                              capture_output=True, text=True, check=True)
    (args.output / f"{name}.native-import.txt").write_text(imported.stdout)
    return {"sourceSHA256": SOURCES[name], "outputSHA256": hashlib.sha256(target.read_bytes()).hexdigest(),
            "frameCount": original.frame_count, "rotationTracksChanged": list(ARM_BONES),
            "otherPackedTracksUnchanged": True, "translationsScalesPrioritiesUnchanged": True,
            "maxArmReachRatio": maximum_reach, "validationStepFrames": .5,
            "errors": errors, "nativeImporterPassed": True}, tracks, actual_tracks


def mesh_preview(args, skeleton, before, after):
    """Actual shell vertices plus a labelled approximate scalp envelope; not live rendering."""
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.patches import Ellipse
    converter_path = Path(r"C:\Users\skunko\AppData\Roaming\Blender Foundation\Blender\5.1\scripts\addons\starfield_blender_extension\MeshConverter.py")
    spec = importlib.util.spec_from_file_location("MeshConverter", converter_path)
    converter = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(converter)
    assets = ROOT / "authoring/local-assets"
    nif = json.loads(converter.ImportNifAsJson(str(assets / "nif/spacesuit_constellation_helmet_go.nif"), False, ""))
    geo = next(g for g in nif["geometries"] if g["mat_path"].endswith("Helmet02.mat"))
    mesh = converter.ImportMeshAsNumpy(str(assets / "geometries" / (geo["geo_mesh_lod"][0]["factory_path"] + ".mesh")))
    vertices = mesh["positions_raw"][::10]
    frames = (35, 45, 58, EQUIP_HAIR_HIDE, 68, 71)
    fig, axes = plt.subplots(2, len(frames), figsize=(18, 7), layout="constrained")
    for column, frame in enumerate(frames):
        old, new = skeleton.pose(before, frame), skeleton.pose(after, frame)
        up = np.array([0., 0., 1.])
        right = old["R_Clavicle"][:3, 3] - old["L_Clavicle"][:3, 3]
        right[2] = 0; right = unit(right)
        basis = np.array([right, np.cross(right, up), up])
        head = old["C_Head"][:3, 3]
        for row, horizontal in enumerate((1, 0)):
            ax = axes[row, column]
            for pose, color, alpha, label in ((old, "#c46a5e", .13, "Original"), (new, "#177eab", .4, "Raised/tilted")):
                shell = pose["R_AnimObject1"]
                points = (vertices @ shell[:3, :3].T + shell[:3, 3] - head) @ basis.T
                ax.scatter(points[:, horizontal], points[:, 2], s=.4, color=color, alpha=alpha, label=label)
                for side in ("L", "R"):
                    arm = np.array([basis @ (pose[f"{side}_{joint}"][:3, 3] - head)
                                    for joint in ("Biceps", "Forearm", "Wrist")])
                    ax.plot(arm[:, horizontal], arm[:, 2], color=color, alpha=.8, lw=1.1)
            ax.add_patch(Ellipse((0, .045), .19 if horizontal else .17, .23,
                                fill=False, edgecolor="#424242", ls="--", lw=1))
            ax.set(xlim=(-.32,.32), ylim=(-.30,.48), aspect="equal",
                   title=f"{'Side' if row == 0 else 'Rear'} · F{frame}")
            ax.grid(alpha=.15)
    axes[0, 0].legend(markerscale=7, fontsize=8)
    fig.suptitle("Constellation transit: shell + arm positions\nDashed outline is an approximate scalp envelope; hair occlusion needs the game test.")
    fig.savefig(args.output / "clearance-preview.png", dpi=140)
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "build/helmet-clearance")
    parser.add_argument("--preview", action="store_true")
    args = parser.parse_args()
    args.output = args.output.resolve()
    (args.output / "before").mkdir(parents=True, exist_ok=True)
    rig_path = ROOT / "build/vanilla-helmet-animations/meshes/actors/human/characterassets/skeleton.rig"
    skeleton = Skeleton(rig_path)
    fit = np.array(json.loads((ROOT / "build/helmet-contact/alignment-report.json").read_text())["headFromGround"])
    api = Calumi(TOOLS / "build/windows/x64/release/CALUMI.Animation.dll")
    report = {"sourceCommit": SOURCE_REF, "liftMeters": LIFT_M, "forwardMeters": FORWARD_M,
              "tiltDegrees": TILT_DEGREES, "equipHairHideFrame": EQUIP_HAIR_HIDE,
              "removalHairReleaseFrame": REMOVAL_HAIR_RELEASE, "clips": {},
              "visualAcceptance": "pending user in-game rear/side view test"}
    for name in SOURCES:
        result, before, after = build_clip(name, args, api, skeleton, rig_path, fit)
        report["clips"][name] = result
        if args.preview and name == "helmet_held_to_head":
            mesh_preview(args, skeleton, before, after)
    scene_bytes = subprocess.run(["git", "show", f"{SOURCE_REF}:dist/OSF/SuitProtocol/suitprotocol.osf.json"],
                                 cwd=ROOT, capture_output=True, check=True).stdout
    (args.output / "before/suitprotocol.osf.json").write_bytes(scene_bytes)
    document = json.loads(scene_bytes)
    changes = []
    for scene in document["scenes"]:
        for stage in scene["stages"]:
            clip = stage["clips"][0]["file"]
            for cue in stage.get("cue", []):
                if clip.endswith("helmet_held_to_head.af") and cue["id"] == "suitprotocol.hair.hide":
                    expected, target = 68, EQUIP_HAIR_HIDE
                elif clip.endswith("helmet_head_to_held.af") and cue["id"] == "suitprotocol.hair.release":
                    expected, target = 66, REMOVAL_HAIR_RELEASE
                else:
                    continue
                if cue["atFrame"] != expected:
                    raise ValueError("source cue timing changed")
                changes.append({"scene": scene["id"], "cue": cue["id"], "from": expected, "to": target})
                cue["atFrame"] = target
    if len(changes) != 4:
        raise ValueError("expected both removal and both equip paths")
    scene_path = args.output / "suitprotocol.osf.json"
    scene_path.write_text(json.dumps(document, indent=2) + "\n")
    report["cueChanges"] = changes
    report["sceneSHA256"] = hashlib.sha256(scene_path.read_bytes()).hexdigest()
    (args.output / "clearance-report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
