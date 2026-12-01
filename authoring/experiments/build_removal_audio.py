"""Reverse the vanilla Lin recording along the edited Lin removal timeline.

The removal has a 12-frame entry hold, reverses preview F140..120, blends
F120..82 over eight frames, then reverses F82..0. Mirror that edit in audio:
crossfade across the shortened chin adjustment without changing sample pitch.
The original recording starts at preview F3 (padded equip F15 minus 12).
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import wave

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
SOURCE_SHA256 = '19dea60a64f5403d18f0817255f2ca172bbca3d5f245c716211eb0a1d981301d'
CUE_FRAME = 23
CONTACT_FRAME = 63
END_FRAME = 119
GAIN_DB = -6.0


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True,
                        help='Unmodified vgmstream decode of vanilla Lin equip WEM 798178082')
    args = parser.parse_args()
    source = args.source.resolve()
    if digest(source) != SOURCE_SHA256:
        raise ValueError('Expected the pinned, unmodified vanilla Lin equip decode')
    with wave.open(str(source), 'rb') as wav:
        if (wav.getframerate(), wav.getnchannels(), wav.getsampwidth()) != (48000, 1, 2):
            raise ValueError('Expected mono 48 kHz signed 16-bit PCM')
        rate = wav.getframerate()
        samples = np.frombuffer(wav.readframes(wav.getnframes()), '<i2').astype(float)

    frames = CUE_FRAME + np.arange(round((END_FRAME-CUE_FRAME)/30*rate)) * 30/rate
    # Reach: preview = 152 - removalFrame; lift: preview = 122 - removalFrame.
    # Subtract preview F3 to map to recording time. Reads outside the recording
    # are silent, including the entry hold before the original recording's end.
    sample_at = lambda time: np.interp(time*rate, np.arange(len(samples)), samples,
                                      left=0.0, right=0.0)
    reach = sample_at((149-frames)/30)
    lift = sample_at((119-frames)/30)
    blend = np.clip((frames-32)/8, 0, 1)
    blend = blend*blend*(3-2*blend)
    output = ((1-blend)*reach + blend*lift) * 10**(GAIN_DB/20)
    # Eight millisecond boundary fades prevent clicks; the contact is untouched.
    fade = round(rate*.008)
    output[:fade] *= np.linspace(0, 1, fade)
    output[-fade:] *= np.linspace(1, 0, fade)
    output = np.rint(output).astype('<i2')
    window = round(rate*.01)
    rms = np.sqrt(np.mean(output[:len(output)//window*window].astype(float).reshape(-1,window)**2, axis=1))
    peak_seconds = int(np.argmax(rms))*.01
    peak_frame = CUE_FRAME + peak_seconds*30
    if abs(peak_frame-CONTACT_FRAME) > 1:
        raise ValueError(f'Reversed contact peak is not at the handoff: F{peak_frame}')
    # Rejected experiment: keep its output local, never in the deploy payload.
    target = ROOT/'authoring/local/sound-candidates/helmet_unequip_lin_reverse.wav'
    target.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(target), 'wb') as wav:
        wav.setparams((1,2,rate,0,'NONE','not compressed'))
        wav.writeframes(output.tobytes())
    report = dict(source=str(source), sourceSHA256=digest(source), output=str(target),
                  outputSHA256=digest(target), sampleRate=rate, channels=1,
                  gainDb=GAIN_DB, durationSeconds=len(output)/rate,
                  cueFrame=CUE_FRAME, contactFrame=CONTACT_FRAME,
                  mainPeakSeconds=peak_seconds, mainPeakFrame=peak_frame,
                  peakDbfs=float(20*np.log10(np.max(np.abs(output.astype(float)))/32768)),
                  chinCrossfadeFrames=[32,40], endFrame=END_FRAME,
                  qualification='Offline timeline alignment only; live listening and spatial balance pending')
    evidence=ROOT/'build/reversed-removal-audio-20261023'
    evidence.mkdir(parents=True,exist_ok=True)
    (evidence/'audio.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report,indent=2))


if __name__ == '__main__':
    main()
