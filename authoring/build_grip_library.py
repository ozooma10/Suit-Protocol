"""Compile the reviewed grip recipes and their shared reference poses for in-game playback."""
import argparse
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace

import numpy as np
from scipy.interpolate import PchipInterpolator
from scipy.spatial.transform import Rotation

from af_motion import ROOT, RIG, TOOLS, CALUMI, Calumi, Skeleton, prepare_tracks
from bake_constellation_grip import bake
from articulate_helmet_grip import DIGITS, about
from rigid_math import quaternion
from refine_helmet_clearance import solve_arms


def visor_reach(keys, tracks, rig, arms, parents):
    """Compile the earlier faceplate touch into local arm rotations on the shared clip."""
    frames = [key["frame"] for key in keys]
    if frames[0] < 0 or frames[-1] != 49:
        raise ValueError("Faceplate reach must end at the start of the existing grip")
    curves = {side: PchipInterpolator(frames, [key[side] for key in keys]) for side in "LR"}
    rotations = []
    for frame in range(frames[0], 50):
        world = rig.pose(tracks, frame)
        row = []
        for side in "LR":
            offset = curves[side](frame)
            head = world["C_Head"][:3, :3]
            rotation = Rotation.from_rotvec(head @ np.deg2rad(offset[3:])).as_matrix()
            delta = about(rotation, world[side + "_Wrist"][:3, 3], head @ offset[:3] * .001)
            solved, _ = solve_arms(world, delta, (side,))
            for name in arms:
                if name.startswith(side + "_"):
                    row.append(quaternion(np.linalg.solve(solved[parents[name]], solved[name])).round(8).tolist())
        rotations.append(row)
    return rotations


def build(args):
    directory = Path(__file__).parent
    load = lambda path: json.loads(path.read_text(encoding="utf-8"))
    common = load(directory / "constellation-unequip-grip.json")
    catalog = load(directory / "helmet-grips/index.json")
    presets = {"constellation-v1": common.pop("surfaceContact")}
    reaches = {"constellation-v1": common.pop("visorReach")} if "visorReach" in common else {}
    labels = {"constellation-v1": "Constellation"}
    selectors = [{"baseGrip": "constellation-v1", "wornMeshes": [common["wornMesh"]], "ground": common["groundMesh"]}]
    for entry in catalog["entries"]:
        recipe = load(directory / "helmet-grips" / entry["recipe"])
        key = entry["id"]
        labels[key] = entry["name"]
        presets[key] = recipe["surfaceContact"]
        if "visorReach" in recipe:
            reaches[key] = recipe["visorReach"]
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
        equip_fits = load(directory / "helmet-grips/equip-contact.json")
        equip_bones = ["C_Head", "R_AnimObject1"] + [
            side + "_" + joint for side in "LR" for joint in ("Clavicle", "Biceps", "Forearm", "Wrist")]
        equip_reference = {"bones": equip_bones}
        for family, filename in (("lin", "helmet_held_to_head.af"), ("heller", "helmet_held_to_head_heller.af")):
            clip = ROOT / "dist/OSF/SuitProtocol/Animations" / filename
            if hashlib.sha256(clip.read_bytes()).hexdigest() != equip_fits["clips"][family]:
                raise ValueError(f"Equip contact keys do not match {filename}")
            blocks = Calumi(args.calumi).decode(clip, args.rig, tmp / filename.replace(".af", ".json"))["animationBlocks"]
            equip_tracks = prepare_tracks(blocks)
            last = equip_fits["lastFrame"][family]
            samples = []
            for frame in range(last + 1):
                world = rig.pose(equip_tracks, frame, names=equip_bones)
                samples.append([[*quaternion(world[n]).round(8).tolist(), *world[n][:3, 3].round(8).tolist()]
                                for n in equip_bones])
            equip_reference[family] = samples
        for key, offsets in equip_fits["presets"].items():
            presets[key]["equipOffsets"] = offsets
        if reaches:
            source = ROOT / "dist/OSF/SuitProtocol/Animations/helmet_head_to_held.af"
            blocks = Calumi(args.calumi).decode(source, args.rig, tmp/"removal.json")["animationBlocks"]
            source_tracks = prepare_tracks(blocks)
            for key, reach in reaches.items():
                presets[key]["visorReach"] = visor_reach(reach, source_tracks, rig, names[:6], parents)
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
        # Pre-F49 local arm rotations of un-surfaced reference.af (F42..F49) so first-person
        # visorReach transfers cleanly onto helmet_1p_remove.af without shipping a full source table.
        arm_names = names[:6]
        visor_reach_ref = []
        for frame in range(42, 50):
            world = rig.pose(tracks, frame)
            visor_reach_ref.append([
                quaternion(np.linalg.solve(world[parents[n]], world[n])).round(8).tolist()
                for n in arm_names
            ])
    output = {"schema":1,"first":49,"fps":30,"bones":required,"output":names,
              "outputParents":[parents[n] for n in names],"reference":frames,"equipReference":equip_reference,
              "visorReachReference":{"first":42,"frames":visor_reach_ref},
              "presets":presets,"labels":labels,"matches":selectors}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(output,separators=(",",":"))+"\n",encoding="utf-8")


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--rig",type=Path,default=RIG)
    p.add_argument("--calumi",type=Path,default=CALUMI)
    p.add_argument("--tools",type=Path,default=TOOLS)
    p.add_argument("--output",type=Path,default=ROOT/"dist/SFSE/Plugins/SuitProtocol/grip-library.json")
    build(p.parse_args())
