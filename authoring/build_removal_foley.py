"""Build a private removal audition from short, forward-playing vanilla snippets.

No runtime content is changed. Peaks are anchored to the accepted removal clip,
with quiet textures around the two main contacts. All audio remains mono and dry
so a future game emitter can supply positioning without baked-in stereo/reverb.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import wave

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
RATE = 48000
CLIP_SHA256 = '1988e17c62063098ab333b998ab141f765dd801af3349445af411200759b4f08'
SHOTS = [
    dict(name='reach texture', source='ITMHelmetPickup04', start=.28, end=.55,
         anchorFrame=30, peakDbfs=-35, highpass=170, lowpass=4700),
    dict(name='hand contact', source='ITMHelmetPickup02', start=.10, end=.31,
         anchorFrame=55, peakDbfs=-28, highpass=130, lowpass=5500),
    dict(name='helmet release', source='QST_MQ101_Lin_Put_On_Helmet_08_Oneshot',
         start=1.79, end=2.02, anchorFrame=63, peakDbfs=-20, highpass=160, lowpass=5800),
    dict(name='lining movement', source='QST_MQ101_Lin_Put_On_Helmet_08_Oneshot',
         start=2.04, end=2.36, anchorFrame=75, peakDbfs=-32, highpass=190, lowpass=4400),
    dict(name='lowering texture', source='QST_MQ101_Heller_Put_On_Helmet_06_Oneshot',
         start=.72, end=1.00, anchorFrame=107, peakDbfs=-34, highpass=170, lowpass=4500),
]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write_wav(path, samples):
    if not np.isfinite(samples).all() or np.max(np.abs(samples)) >= 1:
        raise ValueError('Non-finite or clipped audio')
    with wave.open(str(path), 'wb') as wav:
        wav.setparams((1, 2, RATE, 0, 'NONE', 'not compressed'))
        wav.writeframes(np.rint(samples*32767).astype('<i2').tobytes())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sources', type=Path, required=True,
                        help='Vanilla audition directory containing manifest.json and wav/')
    parser.add_argument('--ffmpeg', type=Path, required=True)
    parser.add_argument('--stage', action='store_true',
                        help='Also stage the audition WAV in dist for local deployment')
    parser.add_argument('--output', type=Path,
                        default=ROOT/'build/helmet-removal-foley-20261023')
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    clip = ROOT/'dist/OSF/SuitProtocol/Animations/helmet_head_to_held.af'
    if digest(clip) != CLIP_SHA256:
        raise ValueError('Recheck cue placement against the changed removal animation')
    manifest = json.loads((args.sources/'manifest.json').read_text())
    sources = {Path(entry['wav']).stem: entry for entry in manifest}
    mix = np.zeros(round(141/30*RATE))
    contacts, textures = np.zeros_like(mix), np.zeros_like(mix)
    report = []
    for shot in SHOTS:
        source = args.sources/'wav'/(shot['source']+'.wav')
        entry = sources[shot['source']]
        if digest(source) != entry['wav_sha256']:
            raise ValueError(f'Original audition source changed: {source}')
        command = [str(args.ffmpeg), '-nostdin', '-v', 'error', '-i', str(source),
                   '-ss', str(shot['start']), '-t', str(shot['end']-shot['start']),
                   '-af', f"highpass=f={shot['highpass']},lowpass=f={shot['lowpass']}",
                   '-ac', '1', '-ar', str(RATE), '-f', 'f32le', 'pipe:1']
        samples = np.frombuffer(subprocess.run(command, check=True, capture_output=True).stdout,
                                '<f4').astype(float)
        # Fade edit boundaries, preserving the snippet's natural interior attack/decay.
        fade = min(round(.015*RATE), len(samples)//3)
        ramp = np.sin(np.linspace(0, np.pi/2, fade))**2
        samples[:fade] *= ramp
        samples[-fade:] *= ramp[::-1]
        samples *= 10**(shot['peakDbfs']/20)/np.max(np.abs(samples))
        window = round(.005*RATE)
        rms = np.sqrt(np.convolve(samples*samples, np.ones(window)/window, 'valid'))
        peak = int(np.argmax(rms))+window//2
        start = round(shot['anchorFrame']/30*RATE)-peak
        if start < 0 or start+len(samples) > len(mix):
            raise ValueError(f'Shot falls outside removal animation: {shot}')
        mix[start:start+len(samples)] += samples
        stem = contacts if shot['name'] in ('hand contact','helmet release') else textures
        stem[start:start+len(samples)] += samples
        report.append(dict(**shot, sourceSHA256=digest(source), sourceResource=entry['resource'],
                           placedStartFrame=start/RATE*30, placedEndFrame=(start+len(samples))/RATE*30,
                           alignedPeakFrame=(start+peak)/RATE*30, reversed=False, speed=1.0))
    path = output/'helmet-removal-foley.wav'
    write_wav(path, mix)
    write_wav(output/'contacts.wav', contacts)
    write_wav(output/'movement.wav', textures)
    staged = None
    if args.stage:
        staged = ROOT/'dist/Sound/OSF/SuitProtocol/helmet_unequip_foley.wav'
        staged.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, staged)
        if digest(path) != digest(staged):
            raise ValueError('Staged audio differs from audition')
    (output/'timeline.json').write_text(json.dumps(dict(
        animation=str(clip), animationSHA256=CLIP_SHA256, frames=141, fps=30,
        sampleRate=RATE, channels=1, durationSeconds=len(mix)/RATE,
        peakDbfs=float(20*np.log10(np.max(np.abs(mix)))),
        outputSHA256=digest(path), shots=report, stagedPath=str(staged) if staged else None,
        status='Private local candidate; deployment and spatial validation recorded separately'),indent=2)+'\n')
    print(f'Wrote {path}: {len(mix)/RATE:.1f}s, mono, peak {20*np.log10(np.max(np.abs(mix))):.1f} dBFS')
    for shot in report:
        print(f"  F{shot['anchorFrame']}: {shot['name']} ({shot['peakDbfs']} dBFS)")


if __name__ == '__main__':
    main()
