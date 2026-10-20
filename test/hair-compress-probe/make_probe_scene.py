"""Write a private scene with the historical hair-compression cues.

The shipped dist scene stays untouched. The copy is staged only in the private
harness mod. These cues require the historical compression DLL (commit 8b962df);
the current fade-only runtime ignores them. Request-file probes remain separate.

Usage:
    python test/hair-compress-probe/make_probe_scene.py [--out PATH] [--no-fade]

--no-fade also drops the hair opacity cues, so compression can be judged alone.
"""

import argparse
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "dist/OSF/SuitProtocol/suitprotocol.osf.json"
DEFAULT_OUT = ROOT / "build/hair-compress-probe/scene/OSF/SuitProtocol/suitprotocol.osf.json"

# Frames are scene frames of the contact clips (see docs/HELMET_CLEARANCE.md).
# The cues drive the authored Hat (+ HideEar) perf morph in the probe build.
# Equip: start before the observed F33 hairline contact. Press to 0.25 from F24
# over 0.30 s, then full from F33 over 0.25 s; hair.fade_out stays at F59.
# Removal, mirrored (removal F = 134 - equip F): fully pressed instantly at F62
# under the worn helmet, so hair fades in pressed from F67; ease to 0.25 (0.30 s)
# from F96 once the front rim clears, then release (0.60 s) from F105 as the
# shell clears.
CUES = {
    "helmet_held_to_head.af": [(24, "suitprotocol.hair.compress_approach"),
                               (33, "suitprotocol.hair.compress")],
    "helmet_head_to_held.af": [(62, "suitprotocol.hair.compress_hidden"),
                               (96, "suitprotocol.hair.relax_partial"),
                               (105, "suitprotocol.hair.relax")],
}


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", type=Path, default=DEFAULT_OUT)
    ap.add_argument("--no-fade", action="store_true", help="drop hair.fade_* cues")
    args = ap.parse_args()

    document = json.loads(SOURCE.read_text(encoding="utf-8"))
    patched = {name: 0 for name in CUES}
    dropped = 0
    for scene in document["scenes"]:
        for stage in scene["stages"]:
            clips = [Path(clip["file"]).name for clip in stage.get("clips", [])]
            for name, cues in CUES.items():
                if name not in clips:
                    continue
                ids = {cue for _, cue in cues}
                stage["cue"] = [cue for cue in stage.get("cue", []) if cue["id"] not in ids]
                if args.no_fade:
                    kept = [cue for cue in stage.get("cue", []) if not cue["id"].startswith("suitprotocol.hair.fade_")]
                    dropped += len(stage.get("cue", [])) - len(kept)
                    stage["cue"] = kept
                stage.setdefault("cue", []).extend({"atFrame": frame, "id": cue} for frame, cue in cues)
                stage["cue"].sort(key=lambda cue: cue["atFrame"])  # Stable: same-frame order kept.
                patched[name] += 1
    if any(count != 2 for count in patched.values()):
        raise SystemExit(f"expected both variants of each contact clip, patched {patched}")

    args.out.parent.mkdir(parents=True, exist_ok=True)
    text = json.dumps(document, indent=2, ensure_ascii=False) + "\n"
    args.out.write_text(text.replace("\n", "\r\n"), encoding="utf-8", newline="")
    print(f"wrote {args.out} ({patched}, dropped {dropped} fade cues)")


if __name__ == "__main__":
    main()
