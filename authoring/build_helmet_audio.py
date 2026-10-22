"""Rebuild finite helmet-air clips and the release composite (numpy/scipy).

No game audio is sampled. Air is deterministic filtered noise with a quiet fan
fundamental. The release retains the existing credited unseal contact at unity
gain and adds a widening, tapered air tail. No engine gain/loop/filter is needed.
"""
from pathlib import Path
import numpy as np
from scipy.io import wavfile
from scipy.signal import butter, sosfilt

RATE = 48000
OUTPUT = Path(__file__).resolve().parents[1] / "dist/Sound/OSF/SuitProtocol"


def air(seconds, seed, low, high):
    rng = np.random.default_rng(seed)
    noise = rng.standard_normal((round(seconds * RATE), 2))
    filtered = sosfilt(butter(2, [low, high], btype="bandpass", fs=RATE, output="sos"), noise, axis=0)
    return filtered / np.sqrt(np.mean(filtered**2))


def envelope(count, attack, release):
    gain = np.ones(count)
    a, r = round(attack * RATE), round(release * RATE)
    gain[:a] = np.sin(np.linspace(0, np.pi / 2, a)) ** 2
    gain[-r:] = np.cos(np.linspace(0, np.pi / 2, r)) ** 2
    return gain[:, None]


def write(name, samples):
    assert np.isfinite(samples).all() and np.max(np.abs(samples)) < 1
    pcm = np.rint(samples * 32767).astype(np.int16)
    wavfile.write(OUTPUT / name, RATE, pcm)
    print(f"{name}: {len(pcm)/RATE:.2f}s, peak {20*np.log10(np.max(np.abs(samples))):.1f} dBFS, "
          f"RMS {20*np.log10(np.sqrt(np.mean(samples**2))):.1f} dBFS")


def main():
    for index, name in enumerate(["air_a.wav", "air_b.wav"]):
        bed = air(3.2, 710 + index, 120, 800)
        # Close, nearly mono enclosure; no panting, pulse, alarm or breath count.
        bed = 0.8 * bed.mean(axis=1, keepdims=True) + 0.2 * bed
        t = np.arange(len(bed))[:, None] / RATE
        tone = np.sin(2 * np.pi * (83 + index * 4) * t) * 0.0006
        write(name, (bed * 0.006 + tone) * envelope(len(bed), 0.55, 0.85))

    rate, source = wavfile.read(OUTPUT / "unseal.wav")
    assert rate == RATE and source.ndim == 2 and source.shape[1] == 2
    source = source.astype(np.float64) / (np.iinfo(source.dtype).max + 1)
    tail = air(2.25, 713, 180, 3600)
    # Open out after the existing valve sound, then settle back into the world.
    width = np.linspace(0.15, 0.85, len(tail))[:, None]
    tail = ((1 - width) * tail.mean(axis=1, keepdims=True) + width * tail) * 0.013
    tail *= envelope(len(tail), 0.35, 1.5)
    offset = round(0.65 * RATE)
    composite = np.zeros((max(len(source), offset + len(tail)), 2))
    composite[:len(source)] += source
    composite[offset:offset + len(tail)] += tail
    write("release.wav", composite)


if __name__ == "__main__":
    main()
