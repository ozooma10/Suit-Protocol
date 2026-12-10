"""Cut the first-person removal track from the shipped third-person foley.

The first-person removal idle is the third-person route from frame 42, joined
to the tucked hip stow on their shared frame (test/game/first-person/retarget_arms.py).
One track follows the same joins, so the plugin starts a single sound with the
idle. Needs no vanilla sources: both inputs are already in dist.
"""
from __future__ import annotations

import argparse
import wave

import numpy as np

from af_motion import ROOT
from build_removal_foley import RATE, write_wav

SOUNDS = ROOT/'dist/Sound/OSF/SuitProtocol'
FIRST_ROUTE_FRAME = 42  # retarget_arms.FIRST_ROUTE_FRAME
REMOVAL_FRAMES = 141    # helmet_head_to_held.af
STOW_FRAMES = 25        # helmet_held_to_stow_tucked.af
IDLE_FRAMES = 123       # sp_constellation_off_1p.af


def read(name, frames):
    with wave.open(str(SOUNDS/name), 'rb') as wav:
        if (wav.getnchannels(), wav.getsampwidth(), wav.getframerate()) != (1, 2, RATE):
            raise ValueError(f'{name} is not 48 kHz 16-bit mono')
        samples = np.frombuffer(wav.readframes(wav.getnframes()), '<i2').astype(float)/32767
    if len(samples) != round(frames/30*RATE):
        raise ValueError(f'{name} no longer spans its {frames}-frame clip')
    return samples


def build():
    removal = read('helmet_unequip_foley.wav', REMOVAL_FRAMES)
    stow = read('helmet_stow_foley_tucked.wav', STOW_FRAMES)
    cut = round(FIRST_ROUTE_FRAME/30*RATE)
    # The cut must land in the silence between the reach texture and hand contact.
    if np.max(np.abs(removal[cut-RATE//100:cut+RATE//100])) > 1e-4:
        raise ValueError('The first-person cut is no longer silent')
    mix = np.zeros(round(IDLE_FRAMES/30*RATE))
    mix[:len(removal)-cut] = removal[cut:]
    # The stow clip's frame 0 is the removal clip's last frame.
    start = round((REMOVAL_FRAMES-1-FIRST_ROUTE_FRAME)/30*RATE)
    if start+len(stow) != len(mix):
        raise ValueError('Clip lengths have changed. Check the first-person joins.')
    mix[start:] += stow
    return mix


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true', help='Verify the shipped track instead of writing it')
    args = parser.parse_args()
    target = SOUNDS/'helmet_unequip_foley_1p.wav'
    mix = build()
    if args.check:
        if not np.array_equal(np.rint(read(target.name, IDLE_FRAMES)*32767), np.rint(mix*32767)):
            raise SystemExit(f'{target.name} is stale')
    else:
        write_wav(target, mix)
    print(f'{target.name}: {len(mix)/RATE:.1f}s, peak {20*np.log10(np.max(np.abs(mix))):.1f} dBFS')
