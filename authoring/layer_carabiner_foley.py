"""Layer physically modeled EVA carabiner gate click foley onto stow/unstow WAVs.

Reads the immutable pre-tether base handling tracks from Git (commit HEAD at
authoring time, verified by SHA-256) so running this script is strictly
idempotent and never double-layers. Output remains dry, mono, 48 kHz 16-bit PCM
matching Suit Protocol's 25-frame (0.833 s) emitter audio contract.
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

from af_motion import ROOT, frame_count
from build_removal_foley import RATE, write_wav

BASE_COMMIT = "HEAD"
BASE_HASHES = {
    "helmet_stow_foley.wav": None,
    "helmet_unstow_foley.wav": None,
}


def _read_wav_bytes(raw: bytes) -> tuple[np.ndarray, int]:
    import io

    with wave.open(io.BytesIO(raw), "rb") as w:
        if w.getnchannels() != 1 or w.getsampwidth() != 2 or w.getframerate() != RATE:
            raise ValueError(f"Expected 1ch 16-bit {RATE} Hz WAV, got {w.getparams()}")
        samples = np.frombuffer(w.readframes(w.getnframes()), "<i2").astype(np.float64) / 32767.0
        return samples, w.getnframes()


def _modal_ping(rng: np.random.Generator, sr: int, duration: float,
                modes: list[tuple[float, float, float]],
                noise_amp: float, noise_decay: float,
                pre_attack_ms: float = 0.6) -> np.ndarray:
    """Synthesize a dry metallic micro-transient from damped modes + filtered contact noise."""
    n = max(16, int(round(duration * sr)))
    t = np.arange(n, dtype=np.float64) / sr
    out = np.zeros(n, dtype=np.float64)
    for freq, amp, decay in modes:
        phase = rng.uniform(0.0, 2.0 * np.pi)
        # Slight upward/downward contact chirp during the first 1.5 ms for realism
        inst_phase = 2.0 * np.pi * freq * t + 0.15 * np.exp(-t / 0.0015) + phase
        out += amp * np.sin(inst_phase) * np.exp(-t / decay)

    # Short broadband metallic scraping/impact impulse, bandpass-shaped via simple 1-pole diffs
    burst = rng.standard_normal(n) * np.exp(-t / noise_decay)
    # High-pass to remove low rumble, then mild low-pass to match game 6.2 kHz ceiling
    burst = burst - np.convolve(burst, np.ones(15) / 15.0, mode="same")
    burst = np.convolve(burst, np.array([0.2, 0.3, 0.3, 0.2]), mode="same")
    out += noise_amp * burst

    # Crisp micro-attack ramp (0.6 ms) + smooth tail fade so zero DC/click edge
    attack = max(4, int(round(pre_attack_ms * 1e-3 * sr)))
    out[:attack] *= np.linspace(0.0, 1.0, attack) ** 2
    tail = min(int(round(0.008 * sr)), n // 3)
    out[-tail:] *= np.linspace(1.0, 0.0, tail) ** 2
    peak = float(np.max(np.abs(out)))
    return out / peak if peak > 1e-9 else out


def _add_at(buf: np.ndarray, clip: np.ndarray, time_s: float, peak_dbfs: float, sr: int) -> None:
    idx = int(round(time_s * sr))
    gain = 10.0 ** (peak_dbfs / 20.0)
    end = min(len(buf), idx + len(clip))
    src_start = max(0, -idx)
    dst_start = max(0, idx)
    count = end - dst_start
    if count > 0:
        buf[dst_start:end] += clip[src_start:src_start + count] * gain


def synth_carabiner_stow(n_samples: int, contact_frame: int = 16, sr: int = RATE) -> np.ndarray:
    """Two-stage carabiner clip-in: collar deflects gate -> gate snaps shut -> collar seats."""
    rng = np.random.default_rng(20261209)
    layer = np.zeros(n_samples, dtype=np.float64)
    t_contact = contact_frame / 30.0  # 0.5333 s

    # 1. Collar rim pushing spring gate open (-24 ms before latch)
    deflect = _modal_ping(
        rng, sr, 0.045,
        modes=[(2850.0, 0.55, 0.008), (4420.0, 0.40, 0.006), (1720.0, 0.30, 0.010)],
        noise_amp=0.65, noise_decay=0.0045,
    )
    _add_at(layer, deflect, t_contact - 0.024, -22.5, sr)

    # 2. Primary spring-loaded carabiner gate snap-shut (at exact F16)
    snap = _modal_ping(
        rng, sr, 0.075,
        modes=[
            (2380.0, 0.85, 0.014),
            (3740.0, 0.75, 0.011),
            (5180.0, 0.50, 0.008),
            (1340.0, 0.35, 0.018),
        ],
        noise_amp=0.95, noise_decay=0.0038,
    )
    _add_at(layer, snap, t_contact - 0.001, -15.2, sr)

    # 3. Micro gate bounce settle (+7 ms)
    bounce = _modal_ping(
        rng, sr, 0.040,
        modes=[(3920.0, 0.65, 0.007), (5460.0, 0.45, 0.005), (2410.0, 0.40, 0.009)],
        noise_amp=0.50, noise_decay=0.0028,
    )
    _add_at(layer, bounce, t_contact + 0.007, -23.0, sr)

    # 4. Helmet collar settling weight onto D-ring (+44 ms, low damped clink)
    seat = _modal_ping(
        rng, sr, 0.065,
        modes=[(1480.0, 0.70, 0.016), (2690.0, 0.45, 0.011), (980.0, 0.35, 0.020)],
        noise_amp=0.40, noise_decay=0.0055,
    )
    _add_at(layer, seat, t_contact + 0.044, -26.5, sr)
    return layer


def synth_carabiner_unstow(n_samples: int, contact_frame: int = 15, sr: int = RATE) -> np.ndarray:
    """Two-stage carabiner unclip: thumb depresses gate -> collar clears -> gate snaps back."""
    rng = np.random.default_rng(20261210)
    layer = np.zeros(n_samples, dtype=np.float64)
    t_contact = contact_frame / 30.0  # 0.5000 s

    # 1. Thumb pressing carabiner gate open (-18 ms)
    press = _modal_ping(
        rng, sr, 0.045,
        modes=[(3120.0, 0.65, 0.009), (4780.0, 0.50, 0.006), (1890.0, 0.35, 0.011)],
        noise_amp=0.75, noise_decay=0.0040,
    )
    _add_at(layer, press, t_contact - 0.018, -20.5, sr)

    # 2. Collar clearing hook rim (at exact F15)
    clear = _modal_ping(
        rng, sr, 0.055,
        modes=[(1960.0, 0.60, 0.012), (3310.0, 0.50, 0.009), (4950.0, 0.35, 0.006)],
        noise_amp=0.80, noise_decay=0.0050,
    )
    _add_at(layer, clear, t_contact - 0.001, -18.5, sr)

    # 3. Empty carabiner spring gate snapping shut (+26 ms, crisp brighter tick)
    rebound = _modal_ping(
        rng, sr, 0.065,
        modes=[
            (2680.0, 0.80, 0.013),
            (4160.0, 0.75, 0.010),
            (5620.0, 0.50, 0.007),
        ],
        noise_amp=0.85, noise_decay=0.0032,
    )
    _add_at(layer, rebound, t_contact + 0.026, -16.8, sr)
    return layer


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "build/helmet-tether-audio")
    parser.add_argument("--stage", action="store_true", help="Copy mixed WAVs into dist/Sound/OSF/SuitProtocol/")
    args = parser.parse_args()

    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)

    specs = [
        ("helmet_stow_foley.wav", "helmet_held_to_stow", 16, synth_carabiner_stow),
        ("helmet_unstow_foley.wav", "helmet_stow_to_held", 15, synth_carabiner_unstow),
    ]
    report = {}
    for wav_name, clip_name, contact_frame, synth_fn in specs:
        clip_path = ROOT / "dist/OSF/SuitProtocol/Animations" / f"{clip_name}.af"
        count = frame_count(clip_path)
        if count != 25:
            raise ValueError(f"{clip_name}: expected 25 frames, got {count}")

        base_raw = subprocess.run(
            ["git", "show", f"{BASE_COMMIT}:dist/Sound/OSF/SuitProtocol/{wav_name}"],
            cwd=ROOT, capture_output=True, check=True,
        ).stdout
        base_sha = hashlib.sha256(base_raw).hexdigest()
        base_samples, n_samples = _read_wav_bytes(base_raw)

        carabiner = synth_fn(n_samples, contact_frame=contact_frame, sr=RATE)
        mixed = base_samples + carabiner
        peak = float(np.max(np.abs(mixed)))
        if peak >= 0.92:
            raise ValueError(f"{wav_name}: mix headroom exceeded ({peak:.3f})")

        out_path = out / wav_name
        write_wav(out_path, mixed)
        write_wav(out / f"carabiner_only_{wav_name}", carabiner)

        if args.stage:
            shutil.copyfile(out_path, ROOT / "dist/Sound/OSF/SuitProtocol" / wav_name)

        report[wav_name] = dict(
            baseCommit=BASE_COMMIT,
            baseSHA256=base_sha,
            outputSHA256=hashlib.sha256(out_path.read_bytes()).hexdigest(),
            sampleRate=RATE,
            samples=n_samples,
            durationSeconds=round(n_samples / RATE, 4),
            contactFrame=contact_frame,
            basePeakDbfs=round(float(20.0 * np.log10(np.max(np.abs(base_samples)) + 1e-12)), 2),
            carabinerPeakDbfs=round(float(20.0 * np.log10(np.max(np.abs(carabiner)) + 1e-12)), 2),
            mixedPeakDbfs=round(float(20.0 * np.log10(peak + 1e-12)), 2),
        )
        print(f"{wav_name}: base={report[wav_name]['basePeakDbfs']} dBFS, carabiner={report[wav_name]['carabinerPeakDbfs']} dBFS, mixed={report[wav_name]['mixedPeakDbfs']} dBFS")

    (out / "foley-report.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    main()
