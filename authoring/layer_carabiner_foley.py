"""Layer physically modeled EVA carabiner gate click foley onto stow/unstow WAVs.

Reads the immutable pre-tether base handling tracks from Git (commit 45584df,
verified before any carabiner clicks were added) so running this script is strictly
idempotent and never double-layers. Retimes the quiet handling/contact bed cleanly
to the animated-carabiner clips:
- helmet_stow_foley.wav:   30 frames (1.000 s @ 30 fps), metallic clip latch at F18
- helmet_unstow_foley.wav: 34 frames (1.133 s @ 30 fps), soft grab tick at F11,
                           crisp fly-through carabiner unclip click at F21.
Output remains dry, mono, 48 kHz 16-bit PCM.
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

BASE_COMMIT = "45584df"
BASE_HASHES = {
    "helmet_stow_foley.wav": None,
    "helmet_unstow_foley.wav": None,
}
STOW_FRAMES = 30
UNSTOW_FRAMES = 34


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


def synth_carabiner_unstow(n_samples: int, contact_frame: int = 23, grab_frame: int = 11, sr: int = RATE) -> np.ndarray:
    """Two-phase pull-unclip foley: soft grab-load clink at F11 -> crisp side-waist unclip at F23."""
    rng = np.random.default_rng(20261210)
    layer = np.zeros(n_samples, dtype=np.float64)
    t_grab = grab_frame / 30.0      # 0.3667 s
    t_contact = contact_frame / 30.0  # 0.7667 s

    # 0. Subtle collar/D-ring shift tick when hand grips stowed helmet at F11
    grab_tick = _modal_ping(
        rng, sr, 0.045,
        modes=[(1620.0, 0.65, 0.011), (2840.0, 0.40, 0.008), (1050.0, 0.35, 0.014)],
        noise_amp=0.45, noise_decay=0.0050,
    )
    _add_at(layer, grab_tick, t_grab + 0.004, -25.5, sr)

    # 1. Thumb pressing carabiner gate open (-18 ms before F23 unclip)
    press = _modal_ping(
        rng, sr, 0.045,
        modes=[(3120.0, 0.65, 0.009), (4780.0, 0.50, 0.006), (1890.0, 0.35, 0.011)],
        noise_amp=0.75, noise_decay=0.0040,
    )
    _add_at(layer, press, t_contact - 0.018, -20.5, sr)

    # 2. Collar clearing hook rim (at exact F23)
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


def _retime_base(base: np.ndarray, target_frames: int, is_stow: bool, sr: int = RATE) -> np.ndarray:
    """Retime 0.833 s (25-frame) pre-tether base handling audio cleanly to v8 clip lengths.

    Base tracks have clean silence in [0.30, 0.40] s separating early cloth rustle
    ([0.04, 0.30] s) from hip contact ([0.40, 0.76] s, peak ~0.53 s = F16).
    - Stow (28f = 0.933 s): base F16 peak already aligns with F16 side-waist clip; pad tail +3f
      so the 2-link carabiner drop & metallic settle breathe cleanly to the clip end.
    - Unstow (34f = 1.133 s): keep early reach rustle ([0.00, 0.32] s), place soft cloth pull
      rustle across F11..F20, and shift the handling/unclip bed +7f so its peak lands near F23.
    """
    target_samples = int(round((target_frames / 30.0) * sr))
    out = np.zeros(target_samples, dtype=np.float64)
    rustle = base[int(0.04 * sr):int(0.28 * sr)].copy()
    fade = min(int(0.015 * sr), len(rustle) // 4)
    if fade > 0:
        rustle[:fade] *= np.linspace(0.0, 1.0, fade)
        rustle[-fade:] *= np.linspace(1.0, 0.0, fade)

    if is_stow:
        c0 = min(int(0.32 * sr), len(base))
        out[:c0] += base[:c0]
        # Shift contact/settle bed +2 frames (+0.067 s) so peak aligns with F18 fly-through clip.
        s_start = int(0.38 * sr)
        s_end = min(int(0.78 * sr), len(base))
        dst = s_start + int(round((2.0 / 30.0) * sr))
        seg = base[s_start:s_end]
        count = min(len(seg), target_samples - dst)
        if count > 0:
            out[dst:dst + count] += seg[:count]
    else:
        c0 = min(int(0.32 * sr), len(base))
        out[:c0] += base[:c0]
        # Subtle pull rustle across F11..F19 as the helmet swings forward on the carabiner strap.
        i_pull = int(0.35 * sr)
        out[i_pull:i_pull + len(rustle)] += rustle * (10.0 ** (-5.0 / 20.0))
        # Shift contact/unclip handling bed +5 frames (+0.167 s) so peak aligns with F21 unclip.
        s_start = int(0.38 * sr)
        s_end = min(int(0.78 * sr), len(base))
        dst = s_start + int(round((5.0 / 30.0) * sr))
        seg = base[s_start:s_end]
        count = min(len(seg), target_samples - dst)
        if count > 0:
            out[dst:dst + count] += seg[:count]
    return out


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "build/helmet-tether-audio")
    parser.add_argument("--stage", action="store_true", help="Copy mixed WAVs into dist/Sound/OSF/SuitProtocol/")
    args = parser.parse_args()

    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)

    specs = [
        ("helmet_stow_foley.wav", "helmet_held_to_stow", STOW_FRAMES, 18, True, synth_carabiner_stow),
        ("helmet_unstow_foley.wav", "helmet_stow_to_held", UNSTOW_FRAMES, 21, False, synth_carabiner_unstow),
    ]
    report = {}
    for wav_name, clip_name, expected_frames, contact_frame, is_stow, synth_fn in specs:
        clip_path = ROOT / "dist/OSF/SuitProtocol/Animations" / f"{clip_name}.af"
        count = frame_count(clip_path)
        if count != expected_frames:
            raise ValueError(f"{clip_name}: expected {expected_frames} frames, got {count}")

        base_raw = subprocess.run(
            ["git", "show", f"{BASE_COMMIT}:dist/Sound/OSF/SuitProtocol/{wav_name}"],
            cwd=ROOT, capture_output=True, check=True,
        ).stdout
        base_sha = hashlib.sha256(base_raw).hexdigest()
        raw_samples, _ = _read_wav_bytes(base_raw)
        base_samples = _retime_base(raw_samples, target_frames=expected_frames, is_stow=is_stow, sr=RATE)
        n_samples = len(base_samples)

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
