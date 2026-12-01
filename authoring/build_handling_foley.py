"""Build dry, forward-playing hip pickup/stow foley for the 25-frame clips."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import subprocess

import numpy as np

from af_motion import ROOT, frame_count
from asset_io import digest
from build_removal_foley import RATE, write_wav

# The report records clip hashes so later motion changes can be re-auditioned.
PROFILES = {
    'unstow': dict(clip='helmet_stow_to_held', contactFrame=15, shots=[
        dict(source='ITMHelmetPickup04', start=.28, end=.46, frame=5, db=-27),
        dict(source='ITMHelmetPickup02', start=.10, end=.31, frame=15, db=-17),
        dict(source='ITMHelmetPickup04', start=.49, end=.64, frame=21, db=-25),
    ]),
    'stow': dict(clip='helmet_held_to_stow', contactFrame=16, shots=[
        dict(source='ITMHelmetPickup04', start=.28, end=.46, frame=5, db=-27),
        dict(source='ITMHelmetPutdown02', start=.08, end=.30, frame=16, db=-16),
        dict(source='ITMHelmetPickup04', start=.49, end=.64, frame=22, db=-26),
    ]),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sources', type=Path, required=True)
    parser.add_argument('--ffmpeg', type=Path, required=True)
    parser.add_argument('--output', type=Path, default=ROOT/'build/helmet-handling-audio-20261023')
    parser.add_argument('--stage', action='store_true')
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    sources = {Path(e['wav']).stem: e for e in json.loads((args.sources/'manifest.json').read_text())}
    reports = {}
    for name, profile in PROFILES.items():
        clip = ROOT/'dist/OSF/SuitProtocol/Animations'/(profile['clip']+'.af')
        count = frame_count(clip)
        if count != 25:
            raise ValueError('Recheck hip sound timing against changed animation duration')
        mix = np.zeros(round(count/30*RATE))
        shots = []
        for shot in profile['shots']:
            source = args.sources/'wav'/(shot['source']+'.wav')
            entry = sources[shot['source']]
            if digest(source) != entry['wav_sha256']:
                raise ValueError(f'Source changed: {source}')
            command = [str(args.ffmpeg), '-nostdin', '-v', 'error', '-i', str(source),
                       '-ss', str(shot['start']), '-t', str(shot['end']-shot['start']),
                       '-af', 'highpass=f=140,lowpass=f=6000', '-ac', '1', '-ar', str(RATE),
                       '-f', 'f32le', 'pipe:1']
            samples = np.frombuffer(subprocess.run(command, check=True, capture_output=True).stdout, '<f4').astype(float)
            fade = min(round(.015*RATE), len(samples)//3)
            ramp = np.sin(np.linspace(0, np.pi/2, fade))**2
            samples[:fade] *= ramp
            samples[-fade:] *= ramp[::-1]
            samples *= 10**(shot['db']/20)/np.max(np.abs(samples))
            window = round(.005*RATE)
            peak = int(np.argmax(np.convolve(samples*samples, np.ones(window)/window, 'valid')))+window//2
            start = round(shot['frame']/30*RATE)-peak
            if start < 0 or start+len(samples) > len(mix):
                raise ValueError(f'Shot outside {name}: {shot}')
            mix[start:start+len(samples)] += samples
            shots.append(dict(**shot, sourceSHA256=digest(source), sourceResource=entry['resource'],
                              placedStartFrame=start/RATE*30, placedEndFrame=(start+len(samples))/RATE*30,
                              alignedPeakFrame=(start+peak)/RATE*30, reversed=False, speed=1.0))
        path = args.output/f'helmet_{name}_foley.wav'
        write_wav(path, mix)
        if args.stage:
            shutil.copyfile(path, ROOT/'dist/Sound/OSF/SuitProtocol'/path.name)
        reports[name] = dict(animation=str(clip), animationSHA256=digest(clip), frames=count,
                             fps=30, cueFrame=0, contactFrame=profile['contactFrame'], shots=shots,
                             peakDbfs=float(20*np.log10(np.max(np.abs(mix)))), outputSHA256=digest(path))
        print(f'{name}: {count/30:.3f}s, contact F{profile["contactFrame"]}, peak {reports[name]["peakDbfs"]:.1f} dBFS')
    (args.output/'timeline.json').write_text(json.dumps(reports, indent=2)+'\n')


if __name__ == '__main__':
    main()
