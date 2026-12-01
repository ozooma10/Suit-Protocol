"""Build a review-only helmet trajectory candidate and slow mesh previews.

Reads the current AFs, preserves their untouched packed tracks, and writes only
under --output. Does not promote clips, rewrite scenes, deploy, or alter sounds.
Private game geometry and generated movies must stay in ignored build output.
"""
from __future__ import annotations

import argparse
import copy
import json
from pathlib import Path
import subprocess

import numpy as np

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # shared authoring/ modules

from af_motion import (Calumi, ROOT, Skeleton, add_motion_arguments, contact_errors,
                       encode, frame_count, prepare_tracks, tool_module)
from asset_io import digest, load_converter
from prepare_helmet_survey_assets import Archives
from refine_helmet_clearance import (ARM_BONES, FORWARD_M, LIFT_M, PIVOT,
                                     TILT_DEGREES, axis_rotation, solve_arms, weight)
from rigid_math import rotation_error, smoothstep, quaternion, rotation_from_quaternion

CLIPS = (
    ('lin', 'Lin equip', 'helmet_held_to_head', 71, 30, 76),
    ('heller', 'Heller equip', 'helmet_held_to_head_heller', 73, 32, 78),
    ('removal', 'Shared removal', 'helmet_head_to_held', 63, 58, 104),
)
# Independent curves in Lin-equivalent frames. Heller is shifted by two frames;
# removal traverses the same clearance correction in the opposite direction.
CURVES = {
    'liftM': [(24, 0), (42, .080), (55, .080), (64, .015), (71, 0)],
    'forwardM': [(24, 0), (43, .015), (54, .050), (61, .050), (71, 0)],
    'tiltDegrees': [(24, 0), (42, 18), (52, 12), (61, 4), (71, 0)],
    'headTuckDegrees': [(38, 0), (52, 8), (61, 8), (71, 0)],
}
SOURCE_HASHES = {
    'lin': 'c946213f7fe9aa75d81fd570d0fdf6aa98bf898e7dd04e0b4a5e3c924176adab',
    'heller': '45c35a313b194ad5ed6b364a512fdbdc76727d88ca2d18f47cba506bd3530e83',
    'removal': '1988e17c62063098ab333b998ab141f765dd801af3349445af411200759b4f08',
}


def curve(points, frame):
    if frame <= points[0][0]:
        return points[0][1]
    for (a, x), (b, y) in zip(points, points[1:]):
        if frame <= b:
            return x + (y - x) * smoothstep((frame - a) / (b - a))
    return points[-1][1]


def normalized_frame(key, frame):
    return 134 - frame if key == 'removal' else frame - (2 if key == 'heller' else 0)


def candidate_delta(world, frame, values=None):
    """Replace the old rigid clearance correction, rather than stacking on it.

    The old transform rotates around the carrier's mesh-centre pivot and then
    translates that pivot. Its original pivot is therefore recovered exactly
    from the current pivot minus the old translation. Clavicles were unedited.
    """
    right = world['R_Clavicle'][:3, 3] - world['L_Clavicle'][:3, 3]
    right[2] = 0
    right /= np.linalg.norm(right)
    up = np.array([0., 0., 1.])
    forward = np.cross(right, up)
    current_pivot = (world['R_AnimObject1'] @ PIVOT)[:3]
    old_amount = weight(frame)
    old_shift = old_amount * (LIFT_M * up + FORWARD_M * forward)
    original_pivot = current_pivot - old_shift
    old_rotation = axis_rotation(right, np.radians(TILT_DEGREES * old_amount))
    if values is None:
        values = {name: curve(points, frame) for name, points in CURVES.items()}
    new_rotation = axis_rotation(right, np.radians(values['tiltDegrees']))
    new_pivot = original_pivot + values['liftM'] * up + values['forwardM'] * forward
    delta = np.eye(4)
    delta[:3, :3] = new_rotation @ old_rotation.T
    delta[:3, 3] = new_pivot - delta[:3, :3] @ current_pivot
    tuck = axis_rotation(right, np.radians(values['headTuckDegrees']))
    return delta, tuck


def sample_path(points, progress):
    """Monotone cubic coordinates with arc-length timing and stopped endpoints."""
    values = np.array(points, dtype=float)
    # Convert pitch to an approximate shell arc length for balanced timing.
    metric = values * [1., 1., .15 * np.pi / 180]
    spans = np.linalg.norm(np.diff(metric, axis=0), axis=1)
    times = np.r_[0., np.cumsum(spans)]
    times /= times[-1]
    slopes = np.diff(values, axis=0) / np.diff(times)[:, None]
    tangents = np.zeros_like(values)
    for i in range(1, len(values) - 1):
        same = slopes[i - 1] * slopes[i] > 0
        tangents[i, same] = (2 * slopes[i - 1, same] * slopes[i, same] /
                             (slopes[i - 1, same] + slopes[i, same]))
    t = float(np.clip(progress, 0, 1))
    i = min(int(np.searchsorted(times, t, side='right')) - 1, len(times) - 2)
    i = max(0, i)
    span = times[i + 1] - times[i]
    u = (t - times[i]) / span
    return ((2*u**3 - 3*u**2 + 1)*values[i] + (u**3 - 2*u**2 + u)*span*tangents[i] +
            (-2*u**3 + 3*u**2)*values[i + 1] + (u**3 - u**2)*span*tangents[i + 1])


def motion_delta(world, key, frame, args, fit):
    if getattr(args, 'adjustment_data', None):
        f = normalized_frame(key, frame)
        family = 'lin' if key == 'removal' else key
        values = {name: curve(points, f) for name, points in CURVES.items()}
        amount = curve(args.adjustment_data['weight'], f)
        for name, offset in args.adjustment_data['offsets'][family].items():
            values[name] += amount * offset
        return candidate_delta(world, f, values)
    if args.path_data is None:
        return candidate_delta(world, normalized_frame(key, frame))
    family = 'lin' if key == 'removal' else key
    f = 134 - frame if key == 'removal' else frame
    timing = args.path_data['timing'][family]
    start, entry, seat = timing['blendStart'], timing['pathStart'], timing['seat']
    if f <= start or f >= seat:
        return np.eye(4), np.eye(3)
    phase = float(np.clip((f - start) / (entry - start), 0, 1))
    amount = smoothstep(phase)
    tuck_degrees = curve(timing['headTuckDegrees'], f)
    right = world['R_Clavicle'][:3, 3] - world['L_Clavicle'][:3, 3]
    right[2] = 0
    right /= np.linalg.norm(right)
    tuck = axis_rotation(right, np.radians(tuck_degrees))
    head = world['C_Head'].copy()
    head[:3, :3] = tuck @ head[:3, :3]
    end = timing.get('pathEnd', seat)
    lift, forward, tilt = sample_path(args.path_data['points'], (f - entry) / (end - entry))
    pivot = (fit @ PIVOT)[:3]
    relative = np.eye(4)
    relative[:3, :3] = axis_rotation([0, 0, 1], np.radians(tilt))
    relative[:3, 3] = pivot - relative[:3, :3] @ pivot + [lift, forward, 0]
    target = head @ relative @ fit
    original = world['R_AnimObject1']
    q0, q1 = quaternion(original), quaternion(target)
    if np.dot(q0, q1) < 0:
        q1 = -q1
    rotation_amount = smoothstep(phase ** (1. / timing.get('entryRotationLead', 1.)))
    mixed = q0 * (1 - rotation_amount) + q1 * rotation_amount
    target[:3, :3] = rotation_from_quaternion(mixed)
    target[:3, 3] = original[:3, 3] * (1 - amount) + target[:3, 3] * amount
    # Bow the entry out in front of the face before coming over the crown.
    # A straight transform blend cuts through the head even if both ends clear.
    forward_axis = np.cross(right, [0., 0., 1.])
    entry_bow = forward_axis * timing.get('entryForwardM', 0.)
    entry_bow += np.array([0., 0., timing.get('entryLiftM', 0.)])
    target[:3, 3] += entry_bow * 4 * amount * (1 - amount)
    return target @ np.linalg.inv(original), tuck


def build_clip(spec, args, api, skeleton, fit):
    key, label, name, contact, start, end = spec
    if args.path_data:
        if key == 'removal':
            end = max(end, 134 - args.path_data['timing']['lin']['blendStart'])
        else:
            start = min(start, args.path_data['timing'][key]['blendStart'])
    source = ROOT / 'dist/OSF/SuitProtocol/Animations' / (name + '.af')
    if digest(source).lower() != SOURCE_HASHES[key]:
        raise ValueError(f'{key}: source changed; recheck clearance provenance before regenerating')
    decoded = api.decode(source, args.rig, args.output / (key + '.current.json'))
    tracks = prepare_tracks(decoded['animationBlocks'])
    blocks = {b['boneName']: b for b in decoded['animationBlocks']}
    names = (*ARM_BONES, 'C_Head')
    edits = {n: copy.deepcopy(blocks[n]) for n in names}
    for block in edits.values():
        block['rotationSequence'] = []
    max_reach = 0.
    count = frame_count(source)
    for f in range(count):
        world = skeleton.pose(tracks, f)
        delta, tuck = motion_delta(world, key, f, args, fit)
        adjusted, reach = solve_arms(world, delta)
        max_reach = max(max_reach, reach)
        adjusted['C_Head'][:3, :3] = tuck @ world['C_Head'][:3, :3]
        for n in names:
            edits[n]['rotationSequence'].append(
                {'frame': f, 'value': skeleton.local_rotation(n, adjusted)})
    intermediate = args.output / (key + '.edited-tracks.af')
    encode(api, list(edits.values()), args.rig, len(skeleton.bones), intermediate)
    Clip = tool_module('af_blocks', args.tools).Clip
    original = Clip.read(source.read_bytes())
    generated = Clip.read(intermediate.read_bytes())
    result = copy.deepcopy(original)
    indices = {skeleton.index[n] for n in names}
    for i in indices:
        block = copy.deepcopy(generated.blocks[i])
        block.counts[2:] = original.blocks[i].counts[2:]
        block.frames[1:] = original.blocks[i].frames[1:]
        block.payloads[2:] = original.blocks[i].payloads[2:]
        result.blocks[i] = block
    target = args.output / (name + '.af')
    target.write_bytes(result.write())
    packed = Clip.read(target.read_bytes())
    if packed.frame_count != original.frame_count:
        raise ValueError('frame count changed')
    for i, (old, new) in enumerate(zip(original.blocks, packed.blocks)):
        if i not in indices and old != new:
            raise ValueError('unrelated packed track changed')
        if i in indices and (old.counts[2:] != new.counts[2:] or
                             old.frames[1:] != new.frames[1:] or
                             old.payloads[2:] != new.payloads[2:]):
            raise ValueError('translation, scale, or priority changed')
    actual = api.decode(target, args.rig, args.output / (key + '.candidate.json'))
    candidate = prepare_tracks(actual['animationBlocks'])
    errors = dict(helmetPositionM=0., helmetRotationDegrees=0., gripPositionM=0.,
                  gripRotationDegrees=0., headRotationDegrees=0.)
    error_frames = {}
    for f in np.arange(0, count - .75, .5):
        old, new = skeleton.pose(tracks, f), skeleton.pose(candidate, f)
        delta, tuck = motion_delta(old, key, f, args, fit)
        error = np.linalg.inv(delta @ old['R_AnimObject1']) @ new['R_AnimObject1']
        if float(np.linalg.norm(error[:3, 3])) > errors['helmetPositionM']:
            error_frames['helmetPositionM'] = float(f)
        if rotation_error(error) > errors['helmetRotationDegrees']:
            error_frames['helmetRotationDegrees'] = float(f)
        errors['helmetPositionM'] = max(errors['helmetPositionM'], float(np.linalg.norm(error[:3, 3])))
        errors['helmetRotationDegrees'] = max(errors['helmetRotationDegrees'], rotation_error(error))
        head_error = np.eye(4)
        head_error[:3, :3] = (tuck @ old['C_Head'][:3, :3]).T @ new['C_Head'][:3, :3]
        errors['headRotationDegrees'] = max(errors['headRotationDegrees'], rotation_error(head_error))
        for side in ('L', 'R'):
            a = np.linalg.inv(old['R_AnimObject1']) @ old[side + '_Wrist']
            b = np.linalg.inv(new['R_AnimObject1']) @ new[side + '_Wrist']
            e = np.linalg.inv(a) @ b
            errors['gripPositionM'] = max(errors['gripPositionM'], float(np.linalg.norm(e[:3, 3])))
            errors['gripRotationDegrees'] = max(errors['gripRotationDegrees'], rotation_error(e))
    # The larger head-relative sweep interpolates the arm IK between 30 Hz
    # keys. Allow 3 mm trajectory deviation for this review candidate; keep
    # the grip/seat limits unchanged and inspect the decoded AF geometry.
    trajectory_limit = .003 if args.path_data else .002
    if (errors['helmetPositionM'] > trajectory_limit or errors['gripPositionM'] > .002 or
            max(errors[k] for k in errors if k.endswith('Degrees')) > .4):
        raise ValueError(f'{key}: round-trip tolerance failed: {errors}; frames={error_frames}')
    contact_frames = np.arange(contact - 1, contact + .01, .5) if key == 'removal' else np.arange(contact, contact + 2.01, .5)
    contacts = contact_errors(skeleton, candidate, contact_frames, fit, rotation_limit=.15)
    imported = subprocess.run([str(args.importer), str(target), str(args.rig)],
                              check=True, capture_output=True, text=True)
    (args.output / (key + '.native-import.txt')).write_text(imported.stdout)
    bone_names = [b['name'] for b in skeleton.bones]
    frames = np.arange(start, end + .01, .5)
    arrays = {}
    comparison_tracks = tracks
    comparison_hash = digest(source)
    if args.compare_to:
        comparison_path = args.compare_to / (name + '.af')
        comparison_doc = api.decode(comparison_path, args.rig, args.output / (key + '.previous.json'))
        if frame_count(comparison_path) != count:
            raise ValueError('Comparison clip has different frame count')
        comparison_tracks = prepare_tracks(comparison_doc['animationBlocks'])
        comparison_hash = digest(comparison_path)
    for variant, sample in [('current', comparison_tracks), ('candidate', candidate)]:
        worlds = [skeleton.pose(sample, f) for f in frames]
        arrays[variant] = np.array([[w[n] for n in bone_names] for w in worlds])
        arrays[variant + 'Helmet'] = np.array([
            w['C_Head'] @ fit if (key == 'removal' and f < contact) or (key != 'removal' and f >= contact)
            else w['R_AnimObject1'] for f, w in zip(frames, worlds)])
    rest = skeleton.pose({}, 0)
    np.savez_compressed(args.output / (key + '.npz'), **arrays, frames=frames,
                        names=np.array(bone_names), rest=np.array([rest[n] for n in bone_names]))
    return dict(key=key, label=label, sourceSHA256=digest(source), outputSHA256=digest(target),
                frameCount=count, previewFrames=[start, end], contactFrame=contact,
                maxArmReachRatio=max_reach, errors=errors, trajectoryLimitM=trajectory_limit,
                errorFrames=error_frames, contacts=contacts,
                comparisonSHA256=comparison_hash, preservedOtherTracks=True, nativeImporterPassed=True)


def export_assets(args):
    converter = load_converter(args.mesh_converter)
    archives = Archives()
    receipts, meshes = [], {}
    try:
        paths = sorted(args.game_data.glob('Starfield - Meshes[0-9][0-9].ba2'))
        paths += [args.game_data / 'Starfield - MeshesPatch.ba2']
        for path in paths:
            archives.add(path)
        asset_paths = [(label, 'meshes/actors/human/characterassets/female/' + filename + '.nif')
                       for label, filename in [('head', 'femalehead'), ('leftEye', 'lefteye'), ('rightEye', 'righteye')]]
        if args.adjustment_data:
            asset_paths += [(label, 'meshes/clothes/spacesuit_constellation/spacesuit_constellation_' + label + '_m.nif')
                            for label in ('sleeves', 'torso')]
        for label, asset_path in asset_paths:
            path, receipt = archives.extract(asset_path, args.output / 'assets')
            receipts.append(receipt)
            nif = json.loads(converter.ImportNifAsJson(str(path), False, ''))
            geometry = nif['geometries'][0]
            factory = geometry['geo_mesh_lod'][0]['factory_path'].replace('\\', '/')
            path, receipt = archives.extract('geometries/' + factory + '.mesh', args.output / 'assets')
            receipts.append(receipt)
            mesh = converter.ImportMeshAsNumpy(str(path))
            meshes[label + 'Vertices'] = mesh['positions_raw']
            meshes[label + 'Faces'] = mesh['vertex_indices_raw'].reshape(-1, 3)
            meshes[label + 'Weights'] = mesh['weights']
            meshes[label + 'Indices'] = mesh['bone_indices']
            meshes[label + 'Bones'] = np.array(geometry['bone_names'])
            meshes[label + 'Bind'] = np.array([b['matrix'] for b in geometry['bone_infos']])
    finally:
        archives.close()
    helmet_path = ROOT / 'build/vanilla-helmet-videos-20261023/helmet-mesh.npz'
    helmet = np.load(helmet_path)
    meshes.update({name: helmet[name] for name in helmet.files})
    np.savez_compressed(args.output / 'meshes.npz', **meshes)
    return dict(head='Vanilla female base head, unmorphed; not the live character face',
                extracted=receipts, helmetMeshSHA256=digest(helmet_path))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_motion_arguments(parser)
    tools = ROOT.parent / 'Tools/glb2af'
    parser.set_defaults(tools=tools / 'tools', calumi=tools / 'build/windows/x64/release/CALUMI.Animation.dll')
    parser.add_argument('--output', type=Path, default=ROOT / 'build/helmet-face-clearance-20261027')
    parser.add_argument('--game-data', type=Path, default=Path('C:/Program Files (x86)/Steam/steamapps/common/Starfield/Data'))
    parser.add_argument('--mesh-converter', type=Path, required=True)
    parser.add_argument('--path', type=Path, help='Head-relative waypoint and per-family timing JSON')
    parser.add_argument('--adjustments', type=Path, help='Small additive corrections to the first preview curves')
    parser.add_argument('--compare-to', type=Path, help='Previous candidate AF directory for the top preview row')
    args = parser.parse_args()
    args.output = args.output.resolve()
    if not args.output.is_relative_to(ROOT / 'build'):
        parser.error('--output must be inside this repository build directory')
    args.output.mkdir(parents=True, exist_ok=True)
    args.rig = args.rig.resolve()
    args.path_data = json.loads(args.path.read_text()) if args.path else None
    args.adjustment_data = json.loads(args.adjustments.read_text()) if args.adjustments else None
    if args.path and args.adjustments:
        parser.error('Choose --path or --adjustments, not both')
    if args.adjustment_data:
        limits = dict(liftM=.02, forwardM=.02, tiltDegrees=4., headTuckDegrees=2.)
        for family in ('lin', 'heller'):
            offsets = args.adjustment_data['offsets'][family]
            if any(name not in limits or abs(value) > limits[name] for name, value in offsets.items()):
                parser.error('Adjustments exceed the small-correction limits')
    if args.compare_to and args.compare_to.resolve() == args.output:
        parser.error('--compare-to must differ from --output')
    skeleton, api = Skeleton.read(args.rig, args.tools), Calumi(args.calumi)
    fit = np.array(json.loads(args.alignment.read_text())['headFromGround'])
    report = dict(curves=CURVES if not args.path else None, path=args.path_data,
                  adjustments=args.adjustment_data,
                  presentation='full-helmet' if args.adjustment_data else 'cutaway',
                  comparisonLabels=['FIRST PREVIEW' if args.adjustment_data else 'PREVIOUS CANDIDATE' if args.compare_to else 'CURRENT',
                                    'SMALL ADJUSTMENTS' if args.adjustment_data else 'REFINED' if args.path else 'CANDIDATE'],
                  playbackSpeed=.25, sampleStepFrames=.5, sourceFps=30,
                  changedRotationTracks=[*ARM_BONES, 'C_Head'],
                  preview=('Offline comparison with complete helmet, lightly tinted visor and skinned gloves/sleeves. Base female head for both motions; no live blending, hair or character morphs.' if args.adjustment_data else
                           'Offline full-head mesh preview; glass omitted and near shell half removed in side view. Red marks additional head/shell intersections; amber marks overlapping triangles also present in the seated fit. No live blending, hair or face morphs.'),
                  assets=export_assets(args), clips=[])
    for spec in CLIPS:
        report['clips'].append(build_clip(spec, args, api, skeleton, fit))
        print(spec[0], json.dumps(report['clips'][-1]['errors']), flush=True)
    (args.output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(args.output, flush=True)


if __name__ == '__main__':
    main()
