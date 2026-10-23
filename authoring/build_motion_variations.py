"""Build fitted Heller equip, side carry and a left-hand gesture for local use.

Reads pinned installed-game extracts and the accepted held pose. Writes private
build evidence; --promote copies only the five validated new AFs into dist.
No original AFX actions are exported. Runtime scene cues are authored separately.
"""
from __future__ import annotations

import argparse
import copy
import json
import os
from pathlib import Path
import shutil
import subprocess

import numpy as np

from af_motion import (CHANNELS, Calumi, ROOT, Skeleton, add_motion_arguments,
                       compare, contact_errors, encode, frame_count, load_converter, prepare_tracks, sample)
from asset_io import digest
from refine_helmet_clearance import ARM_BONES, axis_rotation, correction, solve_arms
from rigid_math import rotation_error, smoothstep

EQUIP_LEAD = 12
HELLER_HANDOFF = 61 + EQUIP_LEAD
BRIDGE_LAST = 18
CARRY_LAST = 54
ANIMATIONS = ROOT / 'dist/OSF/SuitProtocol/Animations'
SURVEY = ROOT / 'build/vanilla-motion-survey-20261022/sources/meshes/actors/human/animations'
SOURCE_HASHES = {
    'heller': '6a4723ab66f2f807b1c10d2a9b28bd3c6085fea03b1e49bc6c3eb5fa8695e81d',
    'front_hold': 'e28cb27acd717c07975db9feb60f78a4411033c85fa24227c7140f633d1d3e9e',
    'left_gesture': 'af608c21ebf7121e5c301417ee69b889dfea7659db448e68f2a3bc1ae0924a1d',
}


def mesh_preview(args, skeleton, tracks):
    """Offline shell/FK views; body outlines are approximate, not skinned meshes."""
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    from matplotlib.patches import Ellipse
    converter = load_converter(args.mesh_converter)
    assets = ROOT / 'authoring/local-assets'
    nif = json.loads(converter.ImportNifAsJson(str(assets / 'nif/spacesuit_constellation_helmet_go.nif'), False, ''))
    geo = next(g for g in nif['geometries'] if g['mat_path'].endswith('Helmet02.mat'))
    mesh = converter.ImportMeshAsNumpy(str(assets / 'geometries' / (geo['geo_mesh_lod'][0]['factory_path'] + '.mesh')))
    vertices = mesh['positions_raw'][::8]
    samples = [('helmet_held_to_side', 0), ('helmet_held_to_side', 9),
               ('helmet_side_hold', 20), ('helmet_side_gesture', 35),
               ('helmet_side_gesture', 65), ('helmet_held_to_head_heller', 50),
               ('helmet_held_to_head_heller', HELLER_HANDOFF)]
    fig, axes = plt.subplots(2, len(samples), figsize=(21, 9), layout='constrained')
    for column, (name, frame) in enumerate(samples):
        world = skeleton.pose(tracks[name], frame)
        head = world['C_Head'][:3, 3]
        right = world['R_Clavicle'][:3, 3] - world['L_Clavicle'][:3, 3]
        right[2] = 0
        right /= np.linalg.norm(right)
        up = np.array([0., 0., 1.])
        basis = np.array([right, np.cross(right, up), up])
        carrier = world['R_AnimObject1']
        points = (vertices @ carrier[:3, :3].T + carrier[:3, 3] - head) @ basis.T
        for row, horizontal in enumerate((0, 1)):
            ax = axes[row, column]
            ax.scatter(points[:, horizontal], points[:, 2], s=.5, alpha=.35, color='#177eab')
            for side, color in (('L', '#e09b35'), ('R', '#226b53')):
                # Right-arm stages leave the left hand to the live animation graph.
                if side == 'L' and name not in ('helmet_side_gesture', 'helmet_held_to_head_heller'):
                    continue
                arm = np.array([basis @ (world[f'{side}_{j}'][:3, 3] - head)
                                for j in ('Biceps', 'Forearm', 'Wrist')])
                ax.plot(arm[:, horizontal], arm[:, 2], color=color, marker='o', ms=3)
            ax.add_patch(Ellipse((0, .045), .17 if horizontal == 0 else .19, .23,
                                fill=False, edgecolor='#555', ls='--'))
            ax.add_patch(Ellipse((0, -.40), .36 if horizontal == 0 else .23, .55,
                                fill=False, edgecolor='#aaa', ls='--'))
            ax.set(xlim=(-.60, .60), ylim=(-1., .50), aspect='equal',
                   title=f"{name.removeprefix('helmet_')}\n{'Rear' if row == 0 else 'Side'} F{frame}")
            ax.grid(alpha=.15)
    fig.suptitle('Motion variations: actual Constellation shell, arm joints and approximate head/torso outlines\nOffline authoring evidence; cloth, hair, locomotion blends and body clearance require the game.')
    fig.savefig(args.output / 'motion-preview.png', dpi=130)
    plt.close(fig)


def blend_value(a, b, amount, rotation=False):
    a, b = np.asarray(a), np.asarray(b)
    if rotation and a @ b < 0:
        b = -b
    result = a * (1 - amount) + b * amount
    return result / np.linalg.norm(result) if rotation else result


def dense_pose(tracks, frame, names, skeleton):
    result = {}
    for name in names:
        track = tracks.get(name)
        result[name] = {
            'boneName': name, 'boneIndex': skeleton.index[name],
            'rotationSequence': sample(track['rotationSequence'], frame, True).tolist()
                if track and len(track['rotationSequence']) else [1., 0., 0., 0.],
            'translationSequence': sample(track['translationSequence'], frame).tolist()
                if track and len(track['translationSequence']) else [0., 0., 0.],
            'scalarSequence': 1.,
        }
    return result


def blend_pose(a, b, amount):
    result = copy.deepcopy(a)
    for name in a:
        for channel in CHANNELS:
            value = blend_value(a[name][channel], b[name][channel], amount,
                                channel == 'rotationSequence')
            result[name][channel] = value.tolist()
    return result


def pose_blocks(poses):
    return [{'boneName': name, 'boneIndex': poses[0][name]['boneIndex'],
             **{key: [{'frame': f, 'value': pose[name][key]} for f, pose in enumerate(poses)]
                for key in CHANNELS}} for name in poses[0]]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_motion_arguments(parser)
    parser.add_argument('--output', type=Path, default=ROOT / 'build/motion-variations')
    parser.add_argument('--promote', action='store_true')
    parser.add_argument('--preview', action='store_true')
    parser.add_argument('--mesh-converter', type=Path, default=os.environ.get('SUIT_MESH_CONVERTER'))
    args = parser.parse_args()
    if args.preview and not args.mesh_converter:
        parser.error('--preview requires --mesh-converter or SUIT_MESH_CONVERTER')
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    rig = args.rig.resolve()
    if digest(rig) != 'de4a4d3c7e89aadd93dfc728160770e164d50765e41bcaa369e4943b90dbb209':
        raise ValueError('Pinned human rig hash mismatch')
    sk = Skeleton.read(rig, args.tools)
    api = Calumi(args.calumi.resolve())
    fit = np.array(json.loads(args.alignment.read_text())['headFromGround'])
    sources = {}
    reports = {}
    output_tracks = {}

    def read(label, path):
        sources[label] = {'path': str(path), 'sha256': digest(path)}
        if sources[label]['sha256'] != SOURCE_HASHES[label]:
            raise ValueError(f'{label}: pinned source hash mismatch')
        return api.decode(path, rig, out / (label + '.source.json'))

    def write(name, blocks):
        path = out / (name + '.af')
        encode(api, blocks, rig, len(sk.bones), path)
        decoded = api.decode(path, rig, out / (name + '.decoded.json'))
        last = frame_count(path) - 1
        comparison = compare({'animationBlocks': blocks}, decoded, 0, last)
        native = subprocess.run([str(args.importer.resolve()), str(path), str(rig)],
                                capture_output=True, text=True, check=True)
        (out / (name + '.native-import.txt')).write_text(native.stdout, encoding='utf-8')
        reports[name] = {'sha256': digest(path), 'frameCount': last + 1,
                         'seconds': last / 30, 'roundTrip': comparison,
                         'nativeImporterPassed': True}
        output_tracks[name] = prepare_tracks(decoded['animationBlocks'])
        return output_tracks[name]

    heller = read('heller', ROOT / 'authoring/local/mq101-helmet-equip/Data/OSF/SuitProtocolPreview/heller_helmet_equip_preview.af')
    if frame_count(Path(sources['heller']['path'])) != 123:
        raise ValueError('Expected the fitted F2510-2632 Heller crop')
    blocks = copy.deepcopy(heller['animationBlocks'])
    for block in blocks:
        for channel in CHANNELS:
            entries = block[channel]
            if entries:
                initial = sample(entries, 0, channel == 'rotationSequence').tolist()
                for entry in entries:
                    entry['frame'] += EQUIP_LEAD
                block[channel] = [{'frame': 0, 'value': initial}, *entries]
    tracks = prepare_tracks(blocks)
    arms = {b['boneName']: b for b in blocks if b['boneName'] in ARM_BONES}
    for arm in arms.values():
        arm['rotationSequence'] = []
    max_reach = 0.
    for f in range(123 + EQUIP_LEAD):
        world = sk.pose(tracks, f)
        # Reuse the accepted clearance shape, shifted by Heller's two-frame
        # later seating mark. Carrier-local grip and fingers stay unchanged.
        adjusted, reach = solve_arms(world, correction(world, f - 2))
        max_reach = max(max_reach, reach)
        for name in ARM_BONES:
            arms[name]['rotationSequence'].append({'frame': f, 'value': sk.local_rotation(name, adjusted)})
    actual = write('helmet_held_to_head_heller', blocks)
    contacts = contact_errors(sk, actual, np.arange(HELLER_HANDOFF, HELLER_HANDOFF + 2.01, .5), fit)
    reports['helmet_held_to_head_heller'].update(
        handoffFrame=HELLER_HANDOFF, propDestroyFrame=HELLER_HANDOFF+2,
        hairFadeOutFrame=HELLER_HANDOFF-9, maxArmReachRatio=max_reach, contact=contacts)

    original_hold = read('front_hold', ANIMATIONS / 'helmet_hold.af')
    gesture = read('left_gesture', SURVEY / 'melee/unarmed/relaxed_standingthinking_nohelmet01.af')
    hold_tracks = prepare_tracks(original_hold['animationBlocks'])
    gesture_tracks = prepare_tracks(gesture['animationBlocks'])
    right_names = [b['name'] for b in sk.bones if b['name'].startswith('R_')]
    front = dense_pose(hold_tracks, 0, right_names, sk)

    def side_pose(f):
        pose = copy.deepcopy(front)
        native = dense_pose(gesture_tracks, f, right_names, sk)
        # The chargen base starts in the existing hold's arm pose. Use the
        # lower, relaxed arm from the bareheaded idle for a distinct silhouette,
        # retaining the fitted fingers and carrier relationship.
        for name in ('R_Clavicle', 'R_Biceps', 'R_Forearm', 'R_Wrist'):
            pose[name] = native[name]
        # Roll the forearm and occupied hand together so the shell hangs
        # outside the thigh instead of carrying the old inward-facing grip
        # through the leg. Bone lengths and wrist-local grip stay unchanged.
        world = sk.pose(prepare_tracks(pose_blocks([pose, pose])), 0)
        axis = world['R_Wrist'][:3, 3] - world['R_Forearm'][:3, 3]
        roll = axis_rotation(axis, np.radians(100.))
        for name in ('R_Forearm', 'R_Wrist'):
            world[name][:3, :3] = roll @ world[name][:3, :3]
        for name in ('R_Forearm', 'R_Wrist'):
            pose[name]['rotationSequence'] = sk.local_rotation(name, world)
        return pose

    side = side_pose(0)
    bridge = [blend_pose(front, side, smoothstep(f / BRIDGE_LAST)) for f in range(BRIDGE_LAST+1)]
    forward = write('helmet_held_to_side', pose_blocks(bridge))
    backward = write('helmet_side_to_held', pose_blocks(list(reversed(bridge))))
    held = [blend_pose(side_pose(f), side, smoothstep((f - (CARRY_LAST-12)) / 12))
            for f in range(CARRY_LAST+1)]
    side_result = write('helmet_side_hold', pose_blocks(held))

    # Keep the original reach and return speeds; shorten only the long thought
    # hold by blending F35 -> F85, preserving the actual F86-135 lowering.
    # Finish by blending out the later incidental idle movement.
    timeline = [(float(f), None, 0.) for f in range(36)]
    timeline += [(35., 85., smoothstep(f/10)) for f in range(1,11)]
    timeline += [(float(f), None, 0.) for f in range(86,136)]
    timeline += [(135., 220., smoothstep(f/12)) for f in range(1,13)]
    body_names = [b['name'] for b in sk.bones if b['name'].startswith('L_') or
                  b['name'] in ('C_Spine','C_Spine1','C_Spine2','C_Chest','C_Neck','C_Neck1','C_Head')]
    # Neutral upper-body endpoint for smooth mask introduction/removal. The
    # right chain remains exactly the side grip throughout the gesture.
    neutral = dense_pose(gesture_tracks, 0, body_names, sk)
    poses = []
    for f,(source_frame,other,amount) in enumerate(timeline):
        body = dense_pose(gesture_tracks, source_frame, body_names, sk)
        if other is not None:
            body = blend_pose(body, dense_pose(gesture_tracks, other, body_names, sk), amount)
        weight = smoothstep(f/12) * smoothstep((len(timeline)-1-f)/12)
        pose = blend_pose(neutral, body, weight)
        pose.update(copy.deepcopy(side))
        poses.append(pose)
    gesture_result = write('helmet_side_gesture', pose_blocks(poses))

    # Check endpoints and occupied-hand continuity on the actual decoded files.
    # These rigid FK checks do not establish body/helmet mesh clearance in game.
    def difference(a, b):
        return float(np.linalg.norm(a[:3,3]-b[:3,3]))
    reference_front = sk.pose(hold_tracks, 0)
    expected_side = sk.pose(prepare_tracks(pose_blocks([side,side])), 0)
    masked_front = sk.pose({n:v for n,v in hold_tracks.items() if n in right_names},0)
    wrist_travel = difference(masked_front['R_Wrist'], expected_side['R_Wrist'])
    if wrist_travel < .1:
        raise ValueError('Side carry is too similar to the existing hold')
    endpoint_errors = []
    for label,t,f,expected in [
        ('front->side start',forward,0,reference_front),
        ('front->side end',forward,BRIDGE_LAST,expected_side),
        ('side->front start',backward,0,expected_side),
        ('side->front end',backward,BRIDGE_LAST,reference_front),
        ('side loop start',side_result,0,expected_side),
        ('side loop end',side_result,CARRY_LAST,expected_side)]:
        # Evaluate the same right-arm mask over a neutral body.
        world = sk.pose(t,f)
        target = expected
        if 'front' in label and (label.endswith('start') and label.startswith('front') or label.endswith('end') and label.startswith('side->front')):
            target = sk.pose({n:v for n,v in hold_tracks.items() if n in right_names},0)
        error = difference(world['R_AnimObject1'],target['R_AnimObject1'])
        angle = rotation_error(np.linalg.inv(target['R_AnimObject1']) @ world['R_AnimObject1'])
        if error > .001 or angle > .1:
            raise ValueError(f'{label} carrier seam {error} m')
        endpoint_errors.append({'endpoint':label,'carrierPositionErrorM':error,'carrierRotationErrorDegrees':angle})
    ref = np.linalg.inv(expected_side['R_Wrist']) @ expected_side['R_AnimObject1']
    max_grip = 0.
    max_grip_angle = 0.
    for f in np.arange(0,len(poses)-.5,.5):
        world = sk.pose(gesture_result,f)
        grip = np.linalg.inv(world['R_Wrist']) @ world['R_AnimObject1']
        max_grip = max(max_grip, difference(ref,grip))
        max_grip_angle = max(max_grip_angle, rotation_error(np.linalg.inv(ref) @ grip))
    if max_grip > .001 or max_grip_angle > .1:
        raise ValueError(f'gesture disturbed helmet grip: {max_grip} m')
    report = {'sources':sources,'rigSHA256':digest(rig),'clips':reports,
              'endpointChecks':endpoint_errors,'gestureMaxGripPositionErrorM':max_grip,
              'gestureMaxGripRotationErrorDegrees':max_grip_angle,
              'gestureSourceFrames':'0-35, 10-frame blend 35->85, 86-135, 12-frame blend 135->220',
              'sideCarryForearmRollDegrees':100.,
              'sideCarryWristTravelM':wrist_travel,
              'visualAcceptance':'pending in-game'}
    (out/'report.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    if args.preview:
        mesh_preview(args, sk, output_tracks)
    if args.promote:
        for name in reports:
            shutil.copyfile(out/(name+'.af'),ANIMATIONS/(name+'.af'))
    print(json.dumps({'clips':{n:{'frames':v['frameCount'],'seconds':v['seconds']} for n,v in reports.items()},
                      'endpointChecks':endpoint_errors,'gestureGripErrorM':max_grip,'promoted':args.promote},indent=2))


if __name__ == '__main__':
    main()
