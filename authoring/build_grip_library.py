"""Compile the reviewed grip recipes and their shared reference poses for in-game playback."""
import argparse
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace

from af_motion import ROOT, RIG, TOOLS, CALUMI, Calumi, Skeleton, prepare_tracks
from bake_constellation_grip import bake
from articulate_helmet_grip import DIGITS
from rigid_math import quaternion


def build(args):
    directory = Path(__file__).parent
    load = lambda path: json.loads(path.read_text(encoding="utf-8"))
    common = load(directory / "constellation-unequip-grip.json")
    catalog = load(directory / "helmet-grips/index.json")
    presets = {"constellation-v1": common.pop("surfaceContact")}
    labels = {"constellation-v1": "Constellation"}
    selectors = [{"baseGrip": "constellation-v1", "wornMeshes": [common["wornMesh"]], "ground": common["groundMesh"]}]
    for entry in catalog["entries"]:
        recipe = load(directory / "helmet-grips" / entry["recipe"])
        key = entry["id"]
        labels[key] = entry["name"]
        presets[key] = recipe["surfaceContact"]
        selectors.append({"baseGrip": key, "wornMeshes": recipe["wornMeshes"], "ground": recipe["ground"] or ""})
    expected_hashes = set()
    for preset in presets.values():
        preset.pop("channels", None)
        expected_hashes.add(preset.pop("baseSHA256"))
    if hashlib.sha256(args.rig.read_bytes()).hexdigest() != catalog["rigSHA256"]:
        raise ValueError("Reference rig differs from the rig used to fit these grips")
    # The shared sampler avoids AF key quantization. These small lift clearances
    # were measured against the glove triangles on the new interpolation path.
    for preset_id, at in (("h37", 69.0), ("h39", 76.5), ("h55", 67.0)):
        for key in presets[preset_id]["outwardClearanceMm"]:
            key["L"] += max(0.0, 0.8 * (1 - abs(key["frame"] - at) / 2))
    for preset_id, clearance in load(directory / "helmet-grips/female-clearance.json").items():
        presets[preset_id]["femaleOutwardClearanceMm"] = clearance
    names = [side+"_"+joint for side in "LR" for joint in ("Biceps","Forearm","Wrist")]
    names += [side+"_"+digit+suffix for side in "LR" for digit in DIGITS for suffix in ("","1")]
    names += ["R_AnimObject1"]
    rig = Skeleton.read(args.rig, args.tools)
    parents = {b["name"]: rig.bones[b["parent"]]["name"] for b in rig.bones if b["parent"] >= 0}
    required = sorted(set(names + [parents[n] for n in names] + ["C_Head", "L_Cup","R_Cup"]
                          + [s+"_"+d+"2" for s in "LR" for d in DIGITS]))
    with TemporaryDirectory() as directory_name:
        tmp = Path(directory_name)
        recipe_path = tmp / "reference.json"
        recipe_path.write_text(json.dumps(common))
        base = tmp / "reference.af"
        bake(SimpleNamespace(recipe=recipe_path,rig=args.rig,tools=args.tools,calumi=args.calumi,output=base),tmp)
        if expected_hashes != {hashlib.sha256(base.read_bytes()).hexdigest()}:
            raise ValueError("Grip recipes and shared reference animation have different base hashes")
        blocks = Calumi(args.calumi).decode(base,args.rig,tmp/"decoded.json")["animationBlocks"]
        tracks = prepare_tracks(blocks)
        frames = []
        for frame in range(49,88):
            world = rig.pose(tracks,frame)
            frames.append([[*quaternion(world[n]).round(8).tolist(), *world[n][:3,3].round(8).tolist()] for n in required])
    output = {"schema":1,"first":49,"fps":30,"bones":required,"output":names,
              "outputParents":[parents[n] for n in names],"reference":frames,"presets":presets,"labels":labels,"matches":selectors}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(output,separators=(",",":"))+"\n",encoding="utf-8")


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--rig",type=Path,default=RIG)
    p.add_argument("--calumi",type=Path,default=CALUMI)
    p.add_argument("--tools",type=Path,default=TOOLS)
    p.add_argument("--output",type=Path,default=ROOT/"dist/SFSE/Plugins/SuitProtocol/grip-library.json")
    build(p.parse_args())
