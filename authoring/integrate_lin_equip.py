"""Build Suit Protocol's locally derived Lin equip clip from the fitted preview.

The first pose is held for the native scene crossfade, then the accepted Lin
motion plays at its original speed. Output and validation evidence go to build;
copy the verified AF to dist explicitly. No removal or runtime code is changed.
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

BLEND_FRAMES = 12  # Registered OSF scenes crossfade from the displayed pose for 0.4 s.
HAIR_HIDE_FRAME = 56 + BLEND_FRAMES
HANDOFF_FRAME = 59 + BLEND_FRAMES
PROP_END_FRAME = HANDOFF_FRAME + 2


def main():
    source = ROOT / "authoring/local/mq101-helmet-equip/Data/OSF/SuitProtocolPreview/lin_helmet_equip_preview.af"
    output = ROOT / "build/lin-equip"
    output.mkdir(parents=True, exist_ok=True)
    rig_path = ROOT / "build/vanilla-helmet-animations/meshes/actors/human/characterassets/skeleton.rig"
    api = Calumi(TOOLS / "build/windows/x64/release/CALUMI.Animation.dll")
    source_anim = api.decode(source, rig_path, output / "lin.source.json")
    source_frames = struct.unpack_from("<H", source.read_bytes(), 44)[0]
    if source_frames != 153:
        raise ValueError("Expected the accepted 153-frame Lin preview")
    blocks = copy.deepcopy(source_anim["animationBlocks"])
    for block in blocks:
        for channel in ("rotationSequence", "translationSequence", "scalarSequence"):
            entries = block[channel]
            if not entries:
                continue
            initial = sample(entries, 0, channel == "rotationSequence").tolist()
            for entry in entries:
                entry["frame"] += BLEND_FRAMES
            block[channel] = [{"frame": 0, "value": initial}, *entries]
    target = output / "helmet_held_to_head.af"
    encode(api, blocks, rig_path, len(decode_rig(str(rig_path))["bones"]), target)
    decoded = api.decode(target, rig_path, output / "lin.integrated.json")
    frames = source_frames + BLEND_FRAMES
    if struct.unpack_from("<H", target.read_bytes(), 44)[0] != frames:
        raise ValueError("Encoded duration does not include the blend lead-in")
    # Compare the complete intended output, including the constant lead-in and
    # half-frame interpolation. The only intentional edit is the time offset.
    comparison = compare({"animationBlocks": blocks}, decoded, 0, frames - 1)
    rig = decode_rig(str(rig_path))["bones"]
    data = rig_path.read_bytes()
    binds = [transform(struct.unpack_from("<4f", data, 80 + i * 96), b["pos"])
             for i, b in enumerate(rig)]
    tracks = {b["boneName"]: b for b in decoded["animationBlocks"]}
    fit = np.array(json.loads((ROOT / "build/helmet-contact/alignment-report.json").read_text())["headFromGround"])
    contacts = []
    for frame in range(HAIR_HIDE_FRAME, PROP_END_FRAME + 1):
        world = {}
        for i, bone in enumerate(rig):
            track = tracks.get(bone["name"])
            matrix = binds[i]
            if track:
                matrix = matrix @ transform(
                    sample(track["rotationSequence"], frame, True) if track["rotationSequence"] else [1, 0, 0, 0],
                    sample(track["translationSequence"], frame) if track["translationSequence"] else [0, 0, 0])
            world[bone["name"]] = (world[rig[bone["parent"]]["name"]] @ matrix
                                    if bone["parent"] >= 0 else matrix)
        delta = np.linalg.inv(world["C_Head"] @ fit) @ world["R_AnimObject1"]
        position = float(np.linalg.norm(delta[:3, 3]))
        rotation = float(np.degrees(2 * np.arccos(np.clip(abs(quaternion(delta)[0]), 0, 1))))
        if frame >= HANDOFF_FRAME and (position > .001 or rotation > .1):
            raise ValueError(f"Head-contact tolerance exceeded at frame {frame}")
        contacts.append({"frame": frame, "positionErrorM": position, "rotationErrorDegrees": rotation})
    importer = Path(r"C:\Modding\Starfield\OSF Animation\build\windows\x64\releasedbg\osf-af-import-test.exe")
    native = subprocess.run([str(importer), str(target), str(rig_path)],
                            capture_output=True, text=True, check=True)
    (output / "native-import.txt").write_text(native.stdout)
    report = {"source": str(source), "sourceSHA256": hashlib.sha256(source.read_bytes()).hexdigest(),
              "outputSHA256": hashlib.sha256(target.read_bytes()).hexdigest(),
              "frameCount": frames, "durationSeconds": (frames - 1) / 30,
              "blendLeadInFrames": BLEND_FRAMES, "hairHideFrame": HAIR_HIDE_FRAME,
              "hairReleaseAndRevealFrame": HANDOFF_FRAME, "propDestroyFrame": PROP_END_FRAME,
              "motionComparison": comparison, "contact": contacts,
              "sourceMotionSpeed": 1.0, "nativeImporterPassed": True}
    (output / "integration-report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
