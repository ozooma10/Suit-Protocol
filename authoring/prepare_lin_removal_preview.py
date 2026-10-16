"""Build a private reversed Lin removal scene with the normal protocol cues.

Retain the hand reach and lift at original speed, replace the long chin
adjustment with a short pose blend, and blend the held helmet into the existing
removal endpoint. This writes only local preview content and build evidence.
"""
from __future__ import annotations

import copy
import hashlib
import json
from pathlib import Path
import struct
import subprocess

import numpy as np

from align_helmet_contact import Calumi, quaternion
from clip_native_animation import compare, encode, sample
from prepare_mq101_preview import ROOT, TOOLS, decode_rig, transform

CHANNELS = ("rotationSequence", "translationSequence", "scalarSequence")
LEAD = 12
START = 140
TRIM_FROM = 120
TRIM_TO = 82
TRIM_BLEND = 8
END_BLEND = 18
REACH_END = LEAD + START - TRIM_FROM  # 32
TRIM_END = REACH_END + TRIM_BLEND    # 40
LIFT_END = TRIM_END + TRIM_TO        # 122
LAST = LIFT_END + END_BLEND         # 140
HANDOFF = TRIM_END + TRIM_TO - 59    # 63: fitted helmet still seated
HAIR_HIDE = HANDOFF - 1
HAIR_RELEASE = TRIM_END + TRIM_TO - 56  # 66: inverse of accepted equip window
SCENE_ID = "suitprotocol.preview.lin_removal"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def mix(a, b, u, rotation=False):
    a, b = np.asarray(a), np.asarray(b)
    u = u * u * (3 - 2 * u)
    if rotation and np.dot(a, b) < 0:
        b = -b
    value = a * (1 - u) + b * u
    return value / np.linalg.norm(value) if rotation else value


def main():
    output = ROOT / "build/lin-removal-preview"
    output.mkdir(parents=True, exist_ok=True)
    data_root = ROOT / "authoring/local/lin-removal-preview/Data"
    pack_dir = data_root / "OSF/SuitProtocolRemovalPreview"
    pack_dir.mkdir(parents=True, exist_ok=True)
    source = ROOT / "authoring/local/mq101-helmet-equip/Data/OSF/SuitProtocolPreview/lin_helmet_equip_preview.af"
    # Preserve the pre-Lin endpoint input after the accepted preview becomes
    # the shipped removal. Reading dist here would feed our output back in.
    endpoint = ROOT / "authoring/local/lin-removal-preview/original_removal_endpoint.af"
    rig_path = ROOT / "build/vanilla-helmet-animations/meshes/actors/human/characterassets/skeleton.rig"
    if struct.unpack_from("<H", source.read_bytes(), 44)[0] != 153:
        raise ValueError("Expected the fitted 153-frame Lin equip preview")
    if digest(endpoint) != "83715f09521038625e61b1fc055173d5a5b6d7ef5925f162c177b19d8e942116":
        raise ValueError("Expected the preserved pre-Lin removal endpoint")
    api = Calumi(TOOLS / "build/windows/x64/release/CALUMI.Animation.dll")
    original = api.decode(source, rig_path, output / "lin.source.json")
    end_anim = api.decode(endpoint, rig_path, output / "endpoint.source.json")
    end_tracks = {b["boneName"]: b for b in end_anim["animationBlocks"]}
    endpoint_frame = struct.unpack_from("<H", endpoint.read_bytes(), 44)[0] - 1
    blocks = copy.deepcopy(original["animationBlocks"])
    for old, new in zip(original["animationBlocks"], blocks):
        for key in CHANNELS:
            entries = old[key]
            if not entries:
                continue
            rotation = key == "rotationSequence"
            end_entries = end_tracks.get(old["boneName"], {}).get(key, [])
            end_value = (sample(end_entries, endpoint_frame, rotation) if end_entries
                         else sample(entries, 0, rotation))
            new[key] = []
            for f in range(LAST + 1):
                if f <= LEAD:
                    value = sample(entries, START, rotation)
                elif f <= REACH_END:
                    value = sample(entries, START - (f - LEAD), rotation)
                elif f <= TRIM_END:
                    value = mix(sample(entries, TRIM_FROM, rotation),
                                sample(entries, TRIM_TO, rotation),
                                (f - REACH_END) / TRIM_BLEND, rotation)
                elif f <= LIFT_END:
                    value = sample(entries, TRIM_TO - (f - TRIM_END), rotation)
                else:
                    value = mix(sample(entries, 0, rotation), end_value,
                                (f - LIFT_END) / END_BLEND, rotation)
                new[key].append({"frame": f, "value": np.asarray(value).tolist()})

    rig = decode_rig(str(rig_path))["bones"]
    target = pack_dir / "lin_helmet_removal_preview.af"
    encode(api, blocks, rig_path, len(rig), target)
    decoded = api.decode(target, rig_path, output / "lin.removal.decoded.json")
    if struct.unpack_from("<H", target.read_bytes(), 44)[0] != LAST + 1:
        raise ValueError("Wrong preview frame count")
    comparison = compare({"animationBlocks": blocks}, decoded, 0, LAST)
    rig_data = rig_path.read_bytes()
    binds = [transform(struct.unpack_from("<4f", rig_data, 80 + i * 96), b["pos"])
             for i, b in enumerate(rig)]
    tracks = {b["boneName"]: b for b in decoded["animationBlocks"]}
    fit = np.array(json.loads((ROOT / "build/helmet-contact/alignment-report.json").read_text())["headFromGround"])
    contacts = []
    for frame in range(HAIR_HIDE, HAIR_RELEASE + 1):
        world = {}
        for i, bone in enumerate(rig):
            tr = tracks.get(bone["name"])
            matrix = binds[i]
            if tr:
                matrix = matrix @ transform(
                    sample(tr["rotationSequence"], frame, True) if tr["rotationSequence"] else [1, 0, 0, 0],
                    sample(tr["translationSequence"], frame) if tr["translationSequence"] else [0, 0, 0])
            world[bone["name"]] = (world[rig[bone["parent"]]["name"]] @ matrix
                                    if bone["parent"] >= 0 else matrix)
        delta = np.linalg.inv(world["C_Head"] @ fit) @ world["R_AnimObject1"]
        pos = float(np.linalg.norm(delta[:3, 3]))
        angle = float(np.degrees(2 * np.arccos(np.clip(abs(quaternion(delta)[0]), 0, 1))))
        if frame <= HANDOFF and (pos > .001 or angle > .1):
            raise ValueError(f"Seated handoff mismatch at {frame}")
        contacts.append({"frame": frame, "positionErrorM": pos, "rotationErrorDegrees": angle})

    document = json.loads((ROOT / "dist/OSF/SuitProtocol/suitprotocol.osf.json").read_text())
    scene = next(s for s in document["scenes"] if s["id"] == "suitprotocol.route.helmet.head_to_stowed")
    scene["id"] = SCENE_ID
    scene["name"] = "Suit Protocol Preview - Trimmed Lin Removal"
    contact = scene["stages"][0]
    contact["clips"][0]["file"] = "OSF/SuitProtocolRemovalPreview/lin_helmet_removal_preview.af"
    contact["action"][0]["atFrame"] = HANDOFF
    contact["sound"][0]["atFrame"] = HANDOFF
    for cue in contact["cue"]:
        cue["atFrame"] = (HAIR_HIDE if cue["id"] == "suitprotocol.hair.hide" else
                          HAIR_RELEASE if cue["id"] == "suitprotocol.hair.release" else HANDOFF)
    document["name"] = "Suit Protocol - Private Lin Removal Preview"
    document["scenes"] = [scene]
    pack_path = pack_dir / "lin-removal-preview.osf.json"
    pack_path.write_text(json.dumps(document, indent=2) + "\n")

    importer = Path(r"C:\Modding\Starfield\OSF Animation\build\windows\x64\releasedbg\osf-af-import-test.exe")
    native = subprocess.run([str(importer), str(target), str(rig_path)],
                            capture_output=True, text=True, check=True)
    (output / "native-import.txt").write_text(native.stdout)
    report = {
        "source": str(source), "sourceSHA256": digest(source),
        "endpointSource": str(endpoint), "endpointSHA256": digest(endpoint),
        "output": str(target), "outputSHA256": digest(target), "sceneSHA256": digest(pack_path),
        "sceneId": SCENE_ID, "frameCount": LAST + 1, "durationSeconds": LAST / 30,
        "leadFrames": LEAD, "reverseReachSource": [START, TRIM_FROM],
        "trimBlendSource": [TRIM_FROM, TRIM_TO], "trimBlendFrames": TRIM_BLEND,
        "reverseLiftSource": [TRIM_TO, 0], "heldEndpointBlendFrames": END_BLEND,
        "hairHideFrame": HAIR_HIDE, "helmetHandoffFrame": HANDOFF,
        "hairReleaseFrame": HAIR_RELEASE, "contact": contacts,
        "motionComparison": comparison, "nativeImporterPassed": True,
        "visualAcceptance": "pending in-game preview"
    }
    (output / "preview-report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
