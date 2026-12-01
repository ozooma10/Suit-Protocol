"""Build Suit Protocol's locally derived Lin equip clip from the fitted preview.

The first pose is held for the native scene crossfade, then the accepted Lin
motion plays at its original speed. Output and validation evidence go to build;
copy the verified AF to dist explicitly. No removal or runtime code is changed.
"""
from __future__ import annotations

import argparse
import copy
import json
import subprocess

import numpy as np

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # shared authoring/ modules

from asset_io import digest

from af_motion import (CHANNELS, Calumi, ROOT, Skeleton, add_motion_arguments, compare,
                       contact_errors, encode, frame_count, prepare_tracks, sample)

BLEND_FRAMES = 12  # Registered OSF scenes crossfade from the displayed pose for 0.4 s.
HAIR_HIDE_FRAME = 56 + BLEND_FRAMES
HANDOFF_FRAME = 59 + BLEND_FRAMES
PROP_END_FRAME = HANDOFF_FRAME + 2


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_motion_arguments(parser)
    args = parser.parse_args()
    source = ROOT / "authoring/local/mq101-helmet-equip/Data/OSF/SuitProtocolPreview/lin_helmet_equip_preview.af"
    output = ROOT / "build/lin-equip"
    output.mkdir(parents=True, exist_ok=True)
    rig_path = args.rig.resolve()
    skeleton = Skeleton.read(rig_path, args.tools)
    api = Calumi(args.calumi)
    source_anim = api.decode(source, rig_path, output / "lin.source.json")
    source_frames = frame_count(source)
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
    encode(api, blocks, rig_path, len(skeleton.bones), target)
    decoded = api.decode(target, rig_path, output / "lin.integrated.json")
    frames = source_frames + BLEND_FRAMES
    if frame_count(target) != frames:
        raise ValueError("Encoded duration does not include the blend lead-in")
    # Compare the complete intended output, including the constant lead-in and
    # half-frame interpolation. The only intentional edit is the time offset.
    comparison = compare({"animationBlocks": blocks}, decoded, 0, frames - 1)
    fit = np.array(json.loads(args.alignment.read_text())["headFromGround"])
    contacts = contact_errors(skeleton, prepare_tracks(decoded["animationBlocks"]),
                              range(HAIR_HIDE_FRAME, PROP_END_FRAME + 1), fit, required=lambda frame: frame >= HANDOFF_FRAME)

    native = subprocess.run([str(args.importer), str(target), str(rig_path)],
                            capture_output=True, text=True, check=True)
    (output / "native-import.txt").write_text(native.stdout)
    report = {"source": str(source), "sourceSHA256": digest(source),
              "outputSHA256": digest(target),
              "frameCount": frames, "durationSeconds": (frames - 1) / 30,
              "blendLeadInFrames": BLEND_FRAMES, "hairHideFrame": HAIR_HIDE_FRAME,
              "hairReleaseAndRevealFrame": HANDOFF_FRAME, "propDestroyFrame": PROP_END_FRAME,
              "motionComparison": comparison, "contact": contacts,
              "sourceMotionSpeed": 1.0, "nativeImporterPassed": True}
    (output / "integration-report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
