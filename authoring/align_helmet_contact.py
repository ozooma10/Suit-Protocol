"""Align the Constellation hand prop to the worn shell at head contact.

Offline authoring only. Requires numpy, glb2af/tools, CALUMI.Animation.dll, and
the Starfield Blender extension's MeshConverter.py. No Blender scene is needed.
Private NIF/mesh inputs stay under local-assets; only the two AFs are shipped.
Write to a separate output directory, inspect the report, then copy the AFs.
"""

from __future__ import annotations

import argparse
import copy
import ctypes as ct
import hashlib
import importlib.util
import json
from pathlib import Path
import struct
import sys

import numpy as np


CARRIER = "R_AnimObject1"
# Full alignment covers the visual swap and the existing two-frame overlap.
WINDOWS = {"helmet_head_to_held": (25, 27), "helmet_held_to_head": (56, 58)}
FADE_FRAMES = 12
SOURCE_HASHES = {
    "helmet_head_to_held": "ad7bf7e956e209f7ce7f2de8dcaef8f305b57660d3e680c81495a8f7fe93fff6",
    "helmet_held_to_head": "5983e174a4d47adb6fe5d4aa193ea441b820136957642ac3cff1b29a7f6f2757",
}


class Calumi:
    def __init__(self, path):
        self.dll = ct.CDLL(str(path))
        signatures = {
            "CreateStringContainerC": (ct.c_void_p, []),
            "GetStringFromContainerC": (ct.c_char_p, [ct.c_void_p]),
            "LoadAnimationSceneFromSFBGSFormatAndSaveToJsonC":
                (ct.c_void_p, [ct.POINTER(ct.c_wchar_p), ct.c_int, ct.c_void_p, ct.c_wchar_p]),
            "DeleteAnimationSceneC": (ct.c_bool, [ct.c_void_p]),
            "LoadSFBGSSkeletonRigFromFileC": (ct.c_void_p, [ct.c_wchar_p, ct.c_void_p]),
            "DeleteSkeletonRigC": (ct.c_bool, [ct.c_void_p]),
            "CreateAnimationC": (ct.c_void_p, [ct.c_char_p, ct.c_uint]),
            "DeleteAnimationC": (ct.c_bool, [ct.c_void_p]),
            "CreateAnimBlockC": (ct.c_void_p, [ct.c_char_p, ct.c_int, ct.c_void_p]),
            "AddAnimBlockToAnimationC": (ct.c_bool, [ct.c_void_p, ct.c_void_p, ct.c_bool, ct.c_void_p]),
            "CreateRotationEntryC": (ct.c_void_p, [ct.c_uint16] + [ct.c_float] * 4),
            "CreateTranslationEntryC": (ct.c_void_p, [ct.c_uint16] + [ct.c_double] * 3),
            "CreateScalarEntryC": (ct.c_void_p, [ct.c_uint16, ct.c_float]),
            "SaveAnimationToSFBGSFormatDirectC":
                (ct.c_bool, [ct.c_void_p, ct.c_wchar_p, ct.c_void_p, ct.c_void_p]),
        }
        for kind in ("Rotation", "Translation", "Scalar"):
            signatures[f"Add{kind}SqToAnimBlockC"] = (
                ct.c_bool, [ct.c_void_p, ct.c_void_p, ct.c_uint, ct.c_bool])
            signatures[f"Delete{kind}EntryC"] = (ct.c_bool, [ct.c_void_p])
        for name, (result, args) in signatures.items():
            fn = getattr(self.dll, name)
            fn.restype, fn.argtypes = result, args
        self.error = self.dll.CreateStringContainerC()

    def require(self, value):
        if not value:
            raise RuntimeError(self.dll.GetStringFromContainerC(self.error))
        return value

    def decode(self, clip, rig, output):
        paths = (ct.c_wchar_p * 2)(str(clip), str(rig))
        scene = self.require(self.dll.LoadAnimationSceneFromSFBGSFormatAndSaveToJsonC(
            paths, 2, self.error, str(output)))
        self.dll.DeleteAnimationSceneC(scene)
        # CALUMI's unrelated skeleton dump can contain invalid JSON floats.
        # Decode only the valid animations array, not that trailing dump.
        text = output.read_text()
        start = text.index("[", text.index('"animations"'))
        return json.JSONDecoder().raw_decode(text[start:])[0][0]

    def encode_carrier(self, track, rig_path, bone_count, output):
        rig = self.require(self.dll.LoadSFBGSSkeletonRigFromFileC(str(rig_path), self.error))
        animation = self.require(self.dll.CreateAnimationC(b"helmet_contact", bone_count))
        try:
            block = self.require(self.dll.CreateAnimBlockC(
                CARRIER.encode(), track["boneIndex"], self.error))
            for kind, key in (("Rotation", "rotationSequence"),
                              ("Translation", "translationSequence"),
                              ("Scalar", "scalarSequence")):
                for entry in track[key]:
                    value = entry["value"]
                    if kind == "Rotation":  # JSON WXYZ; C ABI XYZW.
                        value = [*value[1:], value[0]]
                    elif kind == "Scalar":
                        value = [value]
                    ptr = self.require(getattr(self.dll, f"Create{kind}EntryC")(
                        entry["frame"], *value))
                    try:
                        self.require(getattr(self.dll, f"Add{kind}SqToAnimBlockC")(block, ptr, 1, True))
                    finally:
                        getattr(self.dll, f"Delete{kind}EntryC")(ptr)
            self.require(self.dll.AddAnimBlockToAnimationC(animation, block, True, self.error))
            self.require(self.dll.SaveAnimationToSFBGSFormatDirectC(
                animation, str(output), rig, self.error))
        finally:
            self.dll.DeleteAnimationC(animation)
            self.dll.DeleteSkeletonRigC(rig)


def fit_head_from_ground(assets, converter_path):
    spec = importlib.util.spec_from_file_location("MeshConverter", converter_path)
    converter = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(converter)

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


def quaternion(matrix):
    # Largest eigenvector avoids the 180-degree branch of trace-based conversion.
    r = matrix[:3, :3]
    k = np.array([
        [r[0, 0]-r[1, 1]-r[2, 2], r[1, 0]+r[0, 1], r[2, 0]+r[0, 2], r[2, 1]-r[1, 2]],
        [r[1, 0]+r[0, 1], r[1, 1]-r[0, 0]-r[2, 2], r[2, 1]+r[1, 2], r[0, 2]-r[2, 0]],
        [r[2, 0]+r[0, 2], r[2, 1]+r[1, 2], r[2, 2]-r[0, 0]-r[1, 1], r[1, 0]-r[0, 1]],
        [r[2, 1]-r[1, 2], r[0, 2]-r[2, 0], r[1, 0]-r[0, 1], np.trace(r)],
    ])
    _, vectors = np.linalg.eigh(k)
    q = vectors[:, -1][[3, 0, 1, 2]]
    return q if q[0] >= 0 else -q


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
    sys.path.insert(0, str(args.tools.resolve()))
    from af_blocks import Clip
    from af_decode import decode_rig
    from af_retarget import qrot

    def transform(q, t):
        result = np.eye(4)
        result[:3, :3] = np.array([qrot(q, axis) for axis in np.eye(3)]).T
        result[:3, 3] = t
        return result

    args.output.mkdir(parents=True, exist_ok=True)
    api = Calumi(args.calumi.resolve())
    rig_path = args.rig.resolve()
    rig = decode_rig(str(rig_path))
    rig_bytes = rig_path.read_bytes()
    binds = [transform(struct.unpack_from("<4f", rig_bytes, 80 + i * 96), b["pos"])
             for i, b in enumerate(rig["bones"])]
    carrier_index = next(b["idx"] for b in rig["bones"] if b["name"] == CARRIER)
    parent_name = rig["bones"][rig["bones"][carrier_index]["parent"]]["name"]
    head_from_ground, report = fit_head_from_ground(args.assets.resolve(), args.mesh_converter.resolve())
    report["headFromGround"] = head_from_ground.tolist()
    report["clips"] = {}

    def world_poses(animation, frame):
        tracks = {b["boneName"]: b for b in animation["animationBlocks"]}
        world = {}

        def pose(index):
            bone = rig["bones"][index]
            name = bone["name"]
            if name not in world:
                local = binds[index]
                if name in tracks:
                    track = tracks[name]
                    # These authored clips have one rotation/translation key per frame.
                    entries = [track[key][frame] for key in ("rotationSequence", "translationSequence")]
                    if any(e["frame"] != frame for e in entries):
                        raise ValueError("expected dense authored tracks")
                    local = local @ transform(entries[0]["value"], entries[1]["value"])
                world[name] = pose(bone["parent"]) @ local if bone["parent"] >= 0 else local
            return world[name]

        for bone in rig["bones"]:
            pose(bone["idx"])
        return world

    for name, (start, end) in WINDOWS.items():
        source = (args.input / f"{name}.af").resolve()
        if hashlib.sha256(source.read_bytes()).hexdigest() != SOURCE_HASHES[name]:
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
            weight = x * x * (3.0 - 2.0 * x)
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
        api.encode_carrier(track, rig_path, len(rig["bones"]), encoded_path)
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
            max_outside_rotation = max(max_outside_rotation, float(np.degrees(
                2 * np.arccos(np.clip(quaternion(delta)[0], -1, 1)))))
        if max_outside_position > 0.0005 or max_outside_rotation > 0.1:
            raise ValueError("carrier motion outside contact changed beyond AF quantization tolerance")
        errors = []
        for frame in range(start, end + 1):
            actual = world_poses(decoded, frame)[CARRIER]
            target = worlds[frame]["C_Head"] @ head_from_ground
            delta = np.linalg.inv(target) @ actual
            position = float(np.linalg.norm(delta[:3, 3]))
            degrees = float(np.degrees(2 * np.arccos(np.clip(quaternion(delta)[0], -1, 1))))
            if position > 0.001 or degrees > 0.1:
                raise ValueError(f"encoded contact exceeds 1 mm / 0.1 degrees: {frame}: {position}, {degrees}")
            errors.append({"frame": frame, "positionErrorM": position, "rotationErrorDegrees": degrees})
        report["clips"][name] = {
            "frames": frames, "contact": errors, "otherPackedTracksUnchanged": True,
            "outsideContactMaxPositionChangeM": max_outside_position,
            "outsideContactMaxRotationChangeDegrees": max_outside_rotation,
            "sourceSha256": SOURCE_HASHES[name],
            "outputSha256": hashlib.sha256(output.read_bytes()).hexdigest(),
        }
        print(name, report["clips"][name])
    (args.output / "alignment-report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
