"""Build fitted Heller helmet equip for local use.

Reads the pinned fitted Heller extract. Writes private build evidence;
--promote copies only the validated Heller AF into dist.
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
from refine_helmet_clearance import ARM_BONES, correction, solve_arms

EQUIP_LEAD = 12
HELLER_HANDOFF = 61 + EQUIP_LEAD
ANIMATIONS = ROOT / 'dist/OSF/SuitProtocol/Animations'
SOURCE_HASHES = {
    'heller': '6a4723ab66f2f807b1c10d2a9b28bd3c6085fea03b1e49bc6c3eb5fa8695e81d',
}


def mesh_preview(args, skeleton, tracks):
    """Offline helmet shell, arm joints and approximate head/torso outlines."""
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    from matplotlib.patches import Ellipse
    converter = load_converter(args.mesh_converter)
    assets = ROOT / 'authoring/local-assets'
    nif = json.loads(converter.ImportNifAsJson(str(assets / 'nif/spacesuit_constellation_helmet_go.nif'), False, ''))
    geo = next(g for g in nif['geometries'] if g['mat_path'].endswith('Helmet02.mat'))
    mesh = converter.ImportMeshAsNumpy(str(assets / 'geometries' / (geo['geo_mesh_lod'][0]['factory_path'] + '.mesh')))
    vertices = mesh['positions_raw'].astype(float)
    samples = [('helmet_held_to_head_heller', frame)
               for frame in (0, EQUIP_LEAD, 35, 50, HELLER_HANDOFF, 90, 134)]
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
        points = (vertices[::8] @ carrier[:3, :3].T + carrier[:3, 3] - head) @ basis.T
        for row, horizontal in enumerate((0, 1)):
            ax = axes[row, column]
            ax.scatter(points[:, horizontal], points[:, 2], s=.5, alpha=.35, color='#177eab')
            for side, color in (('L', '#e09b35'), ('R', '#226b53')):
                arm = np.array([basis @ (world[f'{side}_{j}'][:3, 3] - head)
                                for j in ('Biceps', 'Forearm', 'Wrist')])
                ax.plot(arm[:, horizontal], arm[:, 2], color=color, marker='o', ms=3)
            ax.add_patch(Ellipse((0, .045), .17 if horizontal == 0 else .19, .23,
                                fill=False, edgecolor='#555', ls='--'))
            ax.add_patch(Ellipse((0, -.40), .36 if horizontal == 0 else .23, .55,
                                fill=False, edgecolor='#aaa', ls='--'))
            ax.set(xlim=(-.70, .70), ylim=(-1.25, .50), aspect='equal',
                   title=f"{name.removeprefix('helmet_')}\n{'Rear' if row == 0 else 'Side'} F{frame}")
            ax.grid(alpha=.15)
    fig.suptitle('Heller equip: Constellation shell, arm joints and approximate head/torso outlines\nOffline authoring evidence; corrective bones, cloth, morphs and locomotion blends require the game.')
    fig.savefig(args.output / 'motion-preview.png', dpi=130)
    plt.close(fig)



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

    report = {'sources': sources, 'rigSHA256': digest(rig), 'clips': reports,
              'visualAcceptance': 'pending in-game'}
    if args.preview:
        mesh_preview(args, sk, output_tracks)
    (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    if args.promote:
        for name in reports:
            shutil.copyfile(out/(name+'.af'),ANIMATIONS/(name+'.af'))
    print(json.dumps({'clips':{n:{'frames':v['frameCount'],'seconds':v['seconds']} for n,v in reports.items()},
                      'promoted':args.promote},indent=2))


if __name__ == '__main__':
    main()
