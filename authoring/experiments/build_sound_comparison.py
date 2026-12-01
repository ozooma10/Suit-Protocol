"""Export actual shipped AF motion and dry audio to a self-contained Space preview.

The mesh and decoded game audio stay in ignored build output. No game assets are
embedded in this source file. The preview approximates masks and rigid placement;
it does not simulate the live engine's crossfades, morphs, cloth or Wwise mix.
"""
from __future__ import annotations

import argparse
import base64
import json
from pathlib import Path
import subprocess
import wave

import numpy as np

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # shared authoring/ modules

from af_motion import Calumi, ROOT, Skeleton, add_motion_arguments, prepare_tracks, frame_count
from asset_io import digest

BONES = ['C_Hips', 'C_Spine', 'C_Chest', 'C_Neck', 'C_Head',
         'L_Biceps', 'L_Forearm', 'L_Wrist', 'R_Biceps', 'R_Forearm', 'R_Wrist']
CLIPS = [
    ('lin', 'Lin equip', 'helmet_held_to_head', 71, 15, 'QST_MQ101_Lin_Put_On_Helmet_08_Oneshot'),
    ('heller', 'Heller equip', 'helmet_held_to_head_heller', 73, 38, 'QST_MQ101_Heller_Put_On_Helmet_06_Oneshot'),
    ('remove', 'Helmet removal', 'helmet_head_to_held', 63, 0, 'helmet_unequip_foley'),
    ('unstow', 'Hip pickup', 'helmet_stow_to_held', 15, 0, 'helmet_unstow_foley'),
    ('stow', 'Hip stow', 'helmet_held_to_stow', 16, 0, 'helmet_stow_foley'),
    ('hold', 'Held pause', 'helmet_hold', -1, 0, None),
]


def pack(values, scale):
    data = np.rint(np.array(values)*scale)
    if np.max(np.abs(data)) > 32767:
        raise ValueError('Preview quantization overflow')
    return base64.b64encode(data.astype('<i2').tobytes()).decode()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_motion_arguments(parser)
    parser.add_argument('--ffmpeg', type=Path, required=True)
    parser.add_argument('--sources', type=Path, default=ROOT/'build/vanilla-helmet-audio-20261023/wav')
    parser.add_argument('--output', type=Path, default=ROOT/'build/helmet-handling-audio-20261023/comparison')
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    skeleton, api = Skeleton.read(args.rig, args.tools), Calumi(args.calumi)
    fit = np.array(json.loads(args.alignment.read_text())['headFromGround'])
    # The shipped tucked-hip authoring placement; live profiles can override it.
    angles = np.radians([16.745165, -150.558502, -58.589766])
    x, y, z = angles
    sx,cx,sy,cy,sz,cz = np.sin(x),np.cos(x),np.sin(y),np.cos(y),np.sin(z),np.cos(z)
    hip = np.eye(4)
    hip[:3,:3] = [[cz*cy,cz*sy*sx-sz*cx,cz*sy*cx+sz*sx],
                  [sz*cy,sz*sy*sx+cz*cx,sz*sy*cx-cz*sx],[-sy,cy*sx,cy*cx]]
    hip[:3,3] = [.180,.085,-.075]
    mesh = np.load(ROOT/'build/vanilla-helmet-videos-20261023/helmet-mesh.npz')
    vertices = mesh['vertices0'][::120]
    result = dict(bones=BONES, shell=pack(vertices,1000), clips=[])
    reports = []
    for key,label,name,contact,delay,sound in CLIPS:
        path = ROOT/'dist/OSF/SuitProtocol/Animations'/(name+'.af')
        decoded = api.decode(path,args.rig,args.output/(key+'.decoded.json'))
        tracks = prepare_tracks(decoded['animationBlocks'])
        if key in ('stow','unstow','hold'):
            tracks = {n:t for n,t in tracks.items() if n.startswith('R_')}
        count = frame_count(path)
        duration = (count-1)/30
        joints, helmets = [], []
        for frame in range(count):
            w = skeleton.pose(tracks,frame)
            head = w['C_Head'][:3,3]
            origin = np.array([0.,0.,head[2]])
            joints.append([(w[n][:3,3]-origin).tolist() for n in BONES])
            h = w['R_AnimObject1'].copy()
            if (key in ('lin','heller') and frame >= contact) or (key=='remove' and frame<contact):
                h = w['C_Head']@fit
            if (key=='unstow' and frame<15) or (key=='stow' and frame>=17):
                h = w['C_Hips']@hip
            h[:3,3] -= origin
            helmets.append(h[:3,:4].reshape(-1))
        # Matrix rotations need finer quantization than positions. Scene dimensions
        # fit safely in the signed range at this scale.
        entry = dict(key=key,label=label,frames=count,duration=duration,contact=contact,
                     cue=delay,positions=pack(joints,1000),helmet=pack(helmets,10000))
        if sound:
            source = (args.sources if key in ('lin','heller') else ROOT/'dist/Sound/OSF/SuitProtocol')/(sound+'.wav')
            wavout = args.output/(key+'.wav')
            mp3 = args.output/(key+'.mp3')
            subprocess.run([str(args.ffmpeg),'-nostdin','-v','error','-y','-i',str(source),
                            '-af',f'adelay={round(delay/30*48000)}S:all=1,apad',
                            '-t',str(duration),'-ac','1','-ar','48000',str(wavout)],check=True)
            subprocess.run([str(args.ffmpeg),'-nostdin','-v','error','-y','-i',str(wavout),
                            '-c:a','libmp3lame','-b:a','64k',str(mp3)],check=True)
            entry['audio'] = base64.b64encode(mp3.read_bytes()).decode()
            with wave.open(str(wavout),'rb') as wav:
                samples = np.frombuffer(wav.readframes(wav.getnframes()),'<i2').astype(float)/32768
            entry['envelope'] = [round(float(np.max(np.abs(a))),3) for a in np.array_split(samples,120)]
            entry['peakDbfs'] = round(float(20*np.log10(np.max(np.abs(samples)))),1)
        result['clips'].append(entry)
        reports.append(dict(key=key,animationSHA256=digest(path),frames=count,duration=duration,
                            audioSHA256=digest(source) if sound else None,contactFrame=contact))
    template = (ROOT/'authoring/experiments/sound_comparison.html').read_text(encoding='utf-8')
    html = template.replace('__COMPARISON_DATA__',json.dumps(result,separators=(',',':')))
    target = args.output/'comparison.html'
    target.write_text(html,encoding='utf-8')
    if target.stat().st_size > 256*1024:
        raise ValueError(f'Space visualization exceeds 256 KiB: {target.stat().st_size}')
    (args.output/'manifest.json').write_text(json.dumps(reports,indent=2)+'\n')
    print(f'{target}: {target.stat().st_size} bytes; {len(reports)} motions')


if __name__ == '__main__':
    main()
