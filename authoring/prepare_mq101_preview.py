"""Prepare private MQ101 motion previews for the player's Constellation helmet.

This is local authoring content, not the production Suit Protocol route. It
recenters the cinematic body pose and rebases the original helmet motion onto
R_AnimObject1 using the verified Constellation head/ground-model alignment.
"""
import copy
import json
from pathlib import Path
import struct
import subprocess
import sys

import numpy as np

from align_helmet_contact import Calumi, quaternion
from clip_native_animation import encode, sample

ROOT = Path(__file__).resolve().parent.parent
TOOLS = Path(r"C:\Modding\Starfield\Tools\glb2af")
sys.path.insert(0, str(TOOLS / "tools"))
from af_decode import decode_rig
from af_retarget import qrot


def transform(q, t):
    m = np.eye(4)
    m[:3, :3] = np.array([qrot(q, axis) for axis in np.eye(3)]).T
    m[:3, 3] = t
    return m


def main():
    local = ROOT / "authoring/local/mq101-helmet-equip"
    output = local / "Data/OSF/SuitProtocolPreview"
    output.mkdir(parents=True, exist_ok=True)
    rig_path = ROOT / "build/vanilla-helmet-animations/meshes/actors/human/characterassets/skeleton.rig"
    rig = decode_rig(str(rig_path))["bones"]
    data = rig_path.read_bytes()
    binds = [transform(struct.unpack_from("<4f", data, 80 + i * 96), b["pos"])
             for i, b in enumerate(rig)]
    head_from_ground = np.array(json.loads((ROOT / "build/helmet-contact/alignment-report.json").read_text())["headFromGround"])
    api = Calumi(TOOLS / "build/windows/x64/release/CALUMI.Animation.dll")
    scenes, reports = [], []
    for name in ("lin", "heller"):
        source = local / f"{name}_helmet_equip.af"
        manifest = json.loads(source.with_suffix(".manifest.json").read_text())
        source_anim = api.decode(source, rig_path, output / f"{name}.source.json")
        tracks = {b["boneName"]: b for b in source_anim["animationBlocks"]}
        frames, handoff = manifest["frameCount"], manifest["handoffFrame"]

        def pose(frame, selected=tracks):
            world = {}
            for i, bone in enumerate(rig):
                track = selected.get(bone["name"])
                local_matrix = binds[i]
                if track:
                    q = sample(track["rotationSequence"], frame, True) if track["rotationSequence"] else [1, 0, 0, 0]
                    t = sample(track["translationSequence"], frame) if track["translationSequence"] else [0, 0, 0]
                    local_matrix = local_matrix @ transform(q, t)
                world[bone["name"]] = (world[rig[bone["parent"]]["name"]] @ local_matrix
                                       if bone["parent"] >= 0 else local_matrix)
            return world

        worlds = [pose(f) for f in range(frames)]
        hips_delta = worlds[0]["C_Hips"] @ np.linalg.inv(binds[6])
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
            root = np.linalg.inv(binds[0]) @ normalized @ world["Root"]
            desired = (world["AnimObjectA"] @ correction if f < handoff
                       else world["C_Head"] @ head_from_ground)
            carrier = np.linalg.inv(binds[27]) @ np.linalg.inv(world["R_Wrist"]) @ desired
            for bone_name, matrix in (("Root", root), ("R_AnimObject1", carrier)):
                edited[bone_name]["rotationSequence"].append({"frame": f, "value": quaternion(matrix).tolist()})
                edited[bone_name]["translationSequence"].append({"frame": f, "value": matrix[:3, 3].tolist()})
        path = output / f"{name}_helmet_equip_preview.af"
        encode(api, list(edited.values()), rig_path, len(rig), path)
        decoded = api.decode(path, rig_path, output / f"{name}.decoded.json")
        actual_tracks = {b["boneName"]: b for b in decoded["animationBlocks"]}
        contacts = []
        for f in (handoff, handoff + 1, handoff + 2):
            actual = pose(f, actual_tracks)
            delta = np.linalg.inv(actual["C_Head"] @ head_from_ground) @ actual["R_AnimObject1"]
            position = float(np.linalg.norm(delta[:3, 3]))
            rotation = float(np.degrees(2*np.arccos(np.clip(abs(quaternion(delta)[0]),0,1))))
            if position > .001 or rotation > .1:
                raise ValueError(f"{name} fitted carrier is outside tolerance: {position}, {rotation}")
            contacts.append({"frame": f, "positionErrorM": position, "rotationErrorDegrees": rotation})
        result = subprocess.run([r"C:\Modding\Starfield\OSF Animation\build\windows\x64\releasedbg\osf-af-import-test.exe",
                                 str(path), str(rig_path)], capture_output=True, text=True, check=True)
        path.with_suffix(".native-import.txt").write_text(result.stdout)
        reports.append({"name": name, "rootNormalization": normalized.tolist(),
                        "propCorrection": correction.tolist(), "contact": contacts,
                        "source": manifest, "bodyTracksUnchanged": True})
        clip = f"OSF/SuitProtocolPreview/{path.name}"
        scenes.append({"id": f"suitprotocol.preview.mq101.{name}",
                       "name": f"Suit Protocol Preview - {name.title()} Helmet Equip",
                       "stages": [{"clips": [clip], "hold": 0, "timer": 2.0,
                                   "action": [{"atFrame": 0, "type": "osf.prop.attach", "prop": "helmet"}]},
                                  {"clips": [clip], "blendIn": 0.2,
                                   "action": [{"atFrame": 0, "type": "osf.prop.attach", "prop": "helmet"},
                                              {"atFrame": handoff, "type": "osf.equipment.equip", "item": "Starfield.esm|0x001E2B17"},
                                              {"atFrame": handoff+2, "type": "osf.prop.destroy", "prop": "helmet"}]},
                                  {"clips": [clip], "hold": True, "timer": 1.0}]})
    scene = {"schema": 1, "name": "Suit Protocol - Private MQ101 Preview", "unlisted": True,
             "hideApparel": False, "clearHeldItems": True, "playerInputLock": True,
             "fade": False, "camera": "scene_orbit", "placement": "followActor",
             "roles": [{"name": "player", "preserveBones": ["Camera Control", "Camera Control FP", "Camera", "CameraTarget", "CamTargetParent"]}],
             "props": {"helmet": {"source": {"form": "Starfield.esm|0x001E2B17"}, "attachmentNode": "R_AnimObject1"}},
             "scenes": scenes}
    (output / "mq101-preview.osf.json").write_text(json.dumps(scene, indent=2)+"\n")
    (local / "preview-fitting.json").write_text(json.dumps(reports, indent=2)+"\n")
    print(json.dumps([{k: r[k] for k in ("name", "contact", "bodyTracksUnchanged")} for r in reports], indent=2))


if __name__ == "__main__":
    main()
