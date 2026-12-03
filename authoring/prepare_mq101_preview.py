"""Prepare private MQ101 motion previews for the player's Constellation helmet.

This is local authoring content, not the production Suit Protocol route. It
recenters the cinematic body pose and rebases the original helmet motion onto
R_AnimObject1 using the verified Constellation head/ground-model alignment.
"""
import argparse
import copy
import json
import subprocess

import numpy as np

from af_motion import Calumi, ROOT, Skeleton, add_motion_arguments, contact_errors, encode, prepare_tracks
from rigid_math import quaternion, transform


def preview_edges(when, target):
    return [
        {"when": when, "to": target},
        {"when": "advance", "id": "next", "label": "Finish" if target == "$end" else "Next",
         "default": True, "to": target},
    ]


def write_preview_content(output, reports):
    helmet = "Starfield.esm|0x001E2B17"
    nodes = []
    for report in reports:
        name = report["name"]
        handoff = report["source"]["handoffFrame"]
        entry = f"suitprotocol.preview.mq101.{name}"
        motion, finish = entry + "/equip", entry + "/finish"
        label = f"Suit Protocol Preview - {name.title()} Helmet Equip"
        clip = f"OSF/SuitProtocolPreview/{name}_helmet_equip_preview.af"
        attach = {"atFrame": 0, "type": "osf.prop.attach", "prop": "helmet"}
        nodes.extend([
            {"id": entry, "name": label, "camera": "scene_orbit",
             "stages": [{"clips": [clip], "hold": 0}], "timer": 2.0,
             "action": [attach], "edges": preview_edges("timer", motion)},
            {"id": motion, "name": label + " - Equip", "clip": clip,
             "action": [attach, {"atFrame": handoff, "type": "osf.equipment.equip", "item": helmet},
                        {"atFrame": handoff + 2, "type": "osf.prop.destroy", "prop": "helmet"}],
             "edges": preview_edges("end", finish)},
            {"id": finish, "name": label + " - Final Hold",
             "stages": [{"clips": [clip], "hold": True}], "timer": 1.0,
             "edges": preview_edges("timer", "$end")},
        ])
    content = {"schema": 2, "name": "Suit Protocol - Private MQ101 Preview", "unlisted": True,
               "playerInputLock": True, "fade": False, "camera": "none", "placement": "followActor",
               "roles": [{"name": "player", "preserveBones": ["Camera Control", "Camera Control FP",
                                                              "Camera", "CameraTarget", "CamTargetParent"]}],
               "props": {"helmet": {"source": {"form": helmet}, "attachmentNode": "R_AnimObject1"}},
               "nodes": nodes}
    (output / "mq101-preview.osf.json").write_text(json.dumps(content, indent=2) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_motion_arguments(parser)
    args = parser.parse_args()
    local = ROOT / "authoring/local/mq101-helmet-equip"
    output = local / "Data/OSF/SuitProtocolPreview"
    output.mkdir(parents=True, exist_ok=True)
    rig_path = args.rig.resolve()
    skeleton = Skeleton.read(rig_path, args.tools)
    binds = skeleton.binds
    head_from_ground = np.array(json.loads(args.alignment.read_text())["headFromGround"])
    api = Calumi(args.calumi)
    reports = []
    for name in ("lin", "heller"):
        source = local / f"{name}_helmet_equip.af"
        manifest = json.loads(source.with_suffix(".manifest.json").read_text())
        source_anim = api.decode(source, rig_path, output / f"{name}.source.json")
        tracks = {b["boneName"]: b for b in source_anim["animationBlocks"]}
        frames, handoff = manifest["frameCount"], manifest["handoffFrame"]

        sampled = prepare_tracks(tracks)
        worlds = [skeleton.pose(sampled, f) for f in range(frames)]
        hips_delta = worlds[0]["C_Hips"] @ np.linalg.inv(binds[skeleton.index["C_Hips"]])
        yaw = np.arctan2(hips_delta[1, 0], hips_delta[0, 0])
        center = worlds[0]["COM"][:3, 3].copy()
        center[2] = 0
        normalized = transform([np.cos(-yaw / 2), 0, 0, np.sin(-yaw / 2)], [0, 0, 0])
        normalized[:3, 3] = -normalized[:3, :3] @ center
        correction = (np.linalg.inv(worlds[handoff]["AnimObjectA"])
                      @ worlds[handoff]["C_Head"] @ head_from_ground)
        edited = copy.deepcopy(tracks)
        for bone_name in ("Root", "R_AnimObject1"):
            edited[bone_name]["rotationSequence"] = []
            edited[bone_name]["translationSequence"] = []
        for f, world in enumerate(worlds):
            root = np.linalg.inv(binds[skeleton.index["Root"]]) @ normalized @ world["Root"]
            desired = (world["AnimObjectA"] @ correction if f < handoff
                       else world["C_Head"] @ head_from_ground)
            carrier = np.linalg.inv(binds[skeleton.index["R_AnimObject1"]]) @ np.linalg.inv(world["R_Wrist"]) @ desired
            for bone_name, matrix in (("Root", root), ("R_AnimObject1", carrier)):
                edited[bone_name]["rotationSequence"].append({"frame": f, "value": quaternion(matrix).tolist()})
                edited[bone_name]["translationSequence"].append({"frame": f, "value": matrix[:3, 3].tolist()})
        path = output / f"{name}_helmet_equip_preview.af"
        encode(api, list(edited.values()), rig_path, len(skeleton.bones), path)
        decoded = api.decode(path, rig_path, output / f"{name}.decoded.json")
        contacts = contact_errors(skeleton, prepare_tracks(decoded["animationBlocks"]),
                                  (handoff, handoff + 1, handoff + 2), head_from_ground)
        result = subprocess.run([str(args.importer), str(path), str(rig_path)],
                                capture_output=True, text=True, check=True)
        path.with_suffix(".native-import.txt").write_text(result.stdout)
        reports.append({"name": name, "rootNormalization": normalized.tolist(),
                        "propCorrection": correction.tolist(), "contact": contacts,
                        "source": manifest, "bodyTracksUnchanged": True})
    write_preview_content(output, reports)
    (local / "preview-fitting.json").write_text(json.dumps(reports, indent=2)+"\n")
    print(json.dumps([{k: r[k] for k in ("name", "contact", "bodyTracksUnchanged")} for r in reports], indent=2))


if __name__ == "__main__":
    main()
