"""Shared AF decoding, sampling, rigid FK and contact validation.

Native tools are loaded only when requested, so CLI help and pure-math checks
work without CALUMI, glb2af or private game assets installed.
"""
from __future__ import annotations

from bisect import bisect_right
import ctypes as ct
import importlib
import json
import os
from pathlib import Path
import struct
import sys

import numpy as np

from asset_io import load_converter
from rigid_math import quaternion, rotation_error, smoothstep, transform

ROOT = Path(__file__).resolve().parents[1]
GLB2AF = Path(os.environ.get("SUIT_GLB2AF", ROOT.parent / "glb2af"))
TOOLS = Path(os.environ.get("SUIT_AF_TOOLS", GLB2AF / "tools"))
RIG = Path(os.environ.get("SUIT_AF_RIG", ROOT / "build/vanilla-helmet-animations/meshes/actors/human/characterassets/skeleton.rig"))
CALUMI = Path(os.environ.get("SUIT_CALUMI", GLB2AF / "build/windows/x64/release/CALUMI.Animation.dll"))
IMPORTER = Path(os.environ.get("SUIT_AF_IMPORTER", ROOT.parent / "OSF Animation/build/windows/x64/releasedbg/osf-af-import-test.exe"))
ALIGNMENT = Path(os.environ.get("SUIT_ALIGNMENT", ROOT / "build/helmet-contact/alignment-report.json"))
CHANNELS = {"rotationSequence": "Rotation", "translationSequence": "Translation", "scalarSequence": "Scalar"}


def add_motion_arguments(parser):
    for name, default in (("tools", TOOLS), ("rig", RIG), ("calumi", CALUMI),
                          ("importer", IMPORTER), ("alignment", ALIGNMENT)):
        parser.add_argument("--" + name, type=Path, default=default)


def tool_module(name, tools=TOOLS):
    tools = Path(tools).resolve()
    if not (tools / (name + ".py")).is_file():
        raise FileNotFoundError(f"{name}.py missing in {tools}; pass --tools or set SUIT_AF_TOOLS")
    existing = sys.modules.get(name)
    if existing is not None and Path(existing.__file__).resolve().parent != tools:
        raise RuntimeError(f"{name} already loaded from another tools directory")
    if str(tools) not in sys.path:
        sys.path.insert(0, str(tools))
    return importlib.import_module(name)


def frame_count(path):
    return struct.unpack_from("<H", Path(path).read_bytes(), 44)[0]


class Keyframes:
    """Prepared immutable samples; build once after editing a track."""
    def __init__(self, entries):
        self.frames = np.array([e["frame"] for e in entries], dtype=float)
        self.values = np.array([e["value"] for e in entries], dtype=float)
        if not np.isfinite(self.frames).all() or np.any(np.diff(self.frames) <= 0):
            raise ValueError("key frames must be finite and strictly increasing")

    def __len__(self):
        return len(self.frames)

    def sample(self, frame, rotation=False):
        if not len(self):
            raise ValueError("cannot sample an empty channel")
        index = int(np.searchsorted(self.frames, frame, side="right"))
        if index == 0:
            value = self.values[0].copy()
        elif index == len(self):
            value = self.values[-1].copy()
        else:
            u = (frame - self.frames[index - 1]) / (self.frames[index] - self.frames[index - 1])
            x, y = self.values[index - 1:index + 1]
            if rotation and np.dot(x, y) < 0:
                y = -y
            value = x * (1 - u) + y * u
        if rotation:
            value = value / np.linalg.norm(value)
        if not np.isfinite(value).all():
            raise ValueError("non-finite animation sample")
        return value


def prepare_tracks(blocks):
    if isinstance(blocks, dict):
        blocks = blocks.values()
    return {b["boneName"]: {**b, **{key: Keyframes(b[key]) for key in CHANNELS}} for b in blocks}


class Skeleton:
    def __init__(self, bones, binds):
        self.bones, self.binds = bones, binds
        self.index = {b["name"]: i for i, b in enumerate(bones)}
        self.order = []
        visiting, complete = set(), set()
        def visit(i):
            if i in complete:
                return
            if i in visiting or not 0 <= i < len(bones):
                raise ValueError("invalid skeleton hierarchy")
            visiting.add(i)
            if bones[i]["parent"] >= 0:
                visit(bones[i]["parent"])
            visiting.remove(i)
            complete.add(i)
            self.order.append(i)
        for i in range(len(bones)):
            visit(i)

    @classmethod
    def read(cls, path, tools=TOOLS):
        path = Path(path)
        bones = tool_module("af_decode", tools).decode_rig(str(path))["bones"]
        data = path.read_bytes()
        binds = [transform(struct.unpack_from("<4f", data, 80 + i * 96), b["pos"])
                 for i, b in enumerate(bones)]
        return cls(bones, binds)

    def pose(self, tracks, frame, *, dense=False, names=None):
        required = set()
        if names is not None:
            for name in names:
                i = self.index[name]
                while i >= 0 and i not in required:
                    required.add(i)
                    i = self.bones[i]["parent"]
        world = {}
        for i in self.order:
            if names is not None and i not in required:
                continue
            bone = self.bones[i]
            track = tracks.get(bone["name"])
            local = self.binds[i]
            if track:
                if dense:
                    entries = [track[key][frame] for key in ("rotationSequence", "translationSequence")]
                    if any(e["frame"] != frame for e in entries):
                        raise ValueError("expected dense authored tracks")
                    q, t = (e["value"] for e in entries)
                else:
                    q = sample(track["rotationSequence"], frame, True) if track["rotationSequence"] else [1, 0, 0, 0]
                    t = sample(track["translationSequence"], frame) if track["translationSequence"] else [0, 0, 0]
                local = local @ transform(q, t)
            world[bone["name"]] = (world[self.bones[bone["parent"]]["name"]] @ local
                                  if bone["parent"] >= 0 else local)
        return world

    def local_rotation(self, name, world):
        index = self.index[name]
        parent = self.bones[index]["parent"]
        local = np.linalg.inv(self.binds[index]) @ (np.linalg.inv(world[self.bones[parent]["name"]])
                if parent >= 0 else np.eye(4)) @ world[name]
        return quaternion(local).tolist()


def contact_errors(skeleton, tracks, frames, fit, *, required=lambda frame: True, position_limit=.001, rotation_limit=.1):
    errors = []
    for frame in frames:
        world = skeleton.pose(tracks, frame, names=("C_Head", "R_AnimObject1"))
        delta = np.linalg.inv(world["C_Head"] @ fit) @ world["R_AnimObject1"]
        position, rotation = float(np.linalg.norm(delta[:3, 3])), rotation_error(delta)
        if required(frame) and (position > position_limit or rotation > rotation_limit):
            raise ValueError(f"head-contact tolerance exceeded at {frame}: {position} m, {rotation} degrees")
        errors.append({"frame": frame, "positionErrorM": position, "rotationErrorDegrees": rotation})
    return errors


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
        encode(self, [track], rig_path, bone_count, output, name="helmet_contact")



def sample(entries, frame, rotation=False):
    """Linear positions and shortest-path normalized linear quaternions."""
    if isinstance(entries, Keyframes):
        return entries.sample(frame, rotation)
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


def encode(api, blocks, rig_path, bone_count, output, name=None):
    rig = api.require(api.dll.LoadSFBGSSkeletonRigFromFileC(str(rig_path), api.error))
    animation = api.require(api.dll.CreateAnimationC((name or output.stem).encode(), bone_count))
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
    exported = prepare_tracks(decoded["animationBlocks"])
    maxima = {key: 0.0 for key in CHANNELS}
    for block in prepare_tracks(source["animationBlocks"]).values():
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
