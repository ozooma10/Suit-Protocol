"""Rebuild the helmet studio's fitted removal clips from the saved grip targets."""

import argparse
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace

from af_motion import CALUMI, RIG, ROOT, TOOLS, Calumi, Skeleton
from bake_constellation_grip import bake, bake_surface_contact


def rebuild(args):
    folder = Path(__file__).with_name("helmet-grips")
    catalog = json.loads((folder / "index.json").read_text(encoding="utf-8"))
    entries = [entry for entry in catalog["entries"] if not args.id or entry["id"] == args.id]
    if not entries:
        raise ValueError(f"Unknown helmet ID {args.id}")
    if hashlib.sha256(args.rig.read_bytes()).hexdigest() != catalog["rigSHA256"]:
        raise ValueError("Use the human skeleton recorded in the helmet grip catalog")

    base = json.loads((folder / catalog["baseRecipe"]).read_text(encoding="utf-8"))
    base.pop("surfaceContact")
    api = Calumi(args.calumi)
    skeleton = Skeleton.read(args.rig, args.tools)
    args.output.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory() as directory:
        temp = Path(directory)
        recipe = temp / "wrist-grip.json"
        recipe.write_text(json.dumps(base), encoding="utf-8")
        base_file = temp / "wrist-grip.af"
        bake(SimpleNamespace(recipe=recipe, rig=args.rig, tools=args.tools,
                             calumi=args.calumi, output=base_file), temp)
        source = base_file.read_bytes()
        for entry in entries:
            grip = json.loads((folder / entry["recipe"]).read_text(encoding="utf-8"))
            packed = bake_surface_contact(grip["surfaceContact"], source, api, skeleton, args.rig, temp)
            if hashlib.sha256(packed).hexdigest() != entry["bakedSHA256"]:
                raise ValueError(f"Rebuilt clip differs from the reviewed clip for {entry['name']}")
            output = args.output / (entry["id"] + ".af")
            output.write_bytes(packed)
            print(entry["id"], entry["name"], flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rig", type=Path, default=RIG)
    parser.add_argument("--tools", type=Path, default=TOOLS)
    parser.add_argument("--calumi", type=Path, default=CALUMI)
    parser.add_argument("--id", help="One studio helmet ID, such as h35; defaults to every entry")
    parser.add_argument("--output", type=Path, default=ROOT / "build/helmet-grips/HelmetReview")
    rebuild(parser.parse_args())
