"""Build the static first-person helmet clips from the installed Starfield rigs."""
import argparse
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "authoring"))
from prepare_helmet_survey_assets import Archives
from retarget_arms import build_motions


def build(master, output):
    assets = Archives()
    scratch = tempfile.TemporaryDirectory()
    try:
        work = Path(scratch.name)
        assets.add(master.parent / "Starfield - Animations.ba2")
        rig_name = "characterassets/skeleton.rig"
        source_rig, _ = assets.extract("meshes/actors/human/" + rig_name, work)
        target_rig, _ = assets.extract("meshes/actors/human/_1stperson/" + rig_name, work)
        durations = build_motions(source_rig, target_rig, output / "OSF/SuitProtocol/Animations", work)
        print("Built first-person clips:", durations)
    finally:
        assets.close()
        scratch.cleanup()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("master", type=Path, help="installed Starfield.esm")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    build(args.master, args.output)
