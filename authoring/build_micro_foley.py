"""Synthesize subtle, dry, reproducible micro-foley WAV stems for Suit Protocol.

Produces mono, 48 kHz, 16-bit PCM WAV stems under dist/Sound/OSF/SuitProtocol/:
- helmet_latch_standard.wav : crisp composite bayonet collar detent click (~0.16 s)
- helmet_latch_heavy.wav    : weighty armored collar cam-lock click (~0.21 s)
- helmet_latch_sleek.wav    : light precision titanium/carbon latch snap (~0.13 s)
- helmet_gasket_hiss.wav    : pneumatic pressure-equalize hiss (~0.45 s)
- helmet_gasket_pop.wav     : soft dry rubber gasket unseat pop (~0.18 s)
- carabiner_rattle_soft.wav : ultra-subtle nylon strap creak + dull shell graze (~0.24 s)
- carabiner_settle_tap.wav  : muted padded-hip polycarbonate settle tap (~0.20 s)
- carabiner_gate_tink.wav   : light steel wire-gate snap / empty recoil (~0.14 s)

All stems are dry mono with generous headroom so OSF Animation / Wwise supplies
3D emitter positioning and environmental acoustics cleanly.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import wave

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
DIST_SOUND = ROOT / "dist/Sound/OSF/SuitProtocol"
RATE = 48000


def write_wav(path: Path, samples: np.ndarray, sr: int = RATE) -> None:
    if samples.ndim != 1 or len(samples) == 0:
        raise ValueError(f"{path.name}: expected non-empty 1D mono array")
    if not np.isfinite(samples).all():
        raise ValueError(f"{path.name}: non-finite samples")
    peak = float(np.max(np.abs(samples)))
    if peak >= 0.98:
        raise ValueError(f"{path.name}: clipped or insufficient headroom (peak={peak:.4f})")
    path.parent.mkdir(parents=True, exist_ok=True)
    pcm = np.rint(samples * 32767.0).astype("<i2")
    with wave.open(str(path), "wb") as wav:
        wav.setparams((1, 2, sr, 0, "NONE", "not compressed"))
        wav.writeframes(pcm.tobytes())


def _band_shape_fft(x: np.ndarray, sr: int, hp_hz: float, lp_hz: float, order: float = 2.0) -> np.ndarray:
    """Zero-phase smooth Butterworth-like magnitude shaping in FFT domain."""
    n = len(x)
    # Pad to reduce wrap-around ringing on short transients
    n_fft = 1 << int(np.ceil(np.log2(max(256, n * 2))))
    spec = np.fft.rfft(x, n=n_fft)
    freqs = np.fft.rfftfreq(n_fft, d=1.0 / sr)
    mag = np.ones_like(freqs)
    if hp_hz > 0.0:
        ratio = np.where(freqs > 1e-6, hp_hz / np.maximum(freqs, 1e-6), 1e6)
        mag *= 1.0 / np.sqrt(1.0 + np.power(np.minimum(ratio, 1e3), 2.0 * order))
        mag[0] = 0.0
    if lp_hz > 0.0:
        ratio = freqs / lp_hz
        mag *= 1.0 / np.sqrt(1.0 + np.power(np.minimum(ratio, 1e3), 2.0 * order))
    y = np.fft.irfft(spec * mag, n=n_fft)[:n]
    return y


def _resonant_band_fft(x: np.ndarray, sr: int, center_hz: float, q: float) -> np.ndarray:
    """Smooth constant-Q resonant bandpass filter in the FFT domain."""
    n = len(x)
    n_fft = 1 << int(np.ceil(np.log2(max(256, n * 2))))
    spec = np.fft.rfft(x, n=n_fft)
    freqs = np.fft.rfftfreq(n_fft, d=1.0 / sr)
    bw = max(25.0, center_hz / max(0.3, q))
    # Lorentzian-squared magnitude response (zero DC, smooth skirts)
    d = (freqs - center_hz) / (0.5 * bw)
    mag = 1.0 / (1.0 + d * d)
    mag[0] = 0.0
    return np.fft.irfft(spec * mag, n=n_fft)[:n]


def _normalize_dbfs(x: np.ndarray, target_dbfs: float) -> np.ndarray:
    x = x - float(np.mean(x))
    peak = float(np.max(np.abs(x)))
    if peak <= 1e-12:
        return np.zeros_like(x)
    return x * ((10.0 ** (target_dbfs / 20.0)) / peak)


def _edge_fade(x: np.ndarray, sr: int, attack_ms: float = 1.0, release_ms: float = 12.0) -> np.ndarray:
    out = x.copy()
    n = len(out)
    a = min(max(4, int(round(attack_ms * 1e-3 * sr))), n // 3)
    r = min(max(8, int(round(release_ms * 1e-3 * sr))), n // 2)
    out[:a] *= np.sin(np.linspace(0.0, 0.5 * np.pi, a)) ** 2
    out[-r:] *= np.sin(np.linspace(0.5 * np.pi, 0.0, r)) ** 2
    return out


def _add_at(buf: np.ndarray, clip: np.ndarray, time_s: float, peak_dbfs: float, sr: int = RATE) -> None:
    idx = int(round(time_s * sr))
    peak = float(np.max(np.abs(clip)))
    if peak <= 1e-12:
        return
    gain = (10.0 ** (peak_dbfs / 20.0)) / peak
    end = min(len(buf), idx + len(clip))
    src_start = max(0, -idx)
    dst_start = max(0, idx)
    count = end - dst_start
    if count > 0:
        buf[dst_start:end] += clip[src_start:src_start + count] * gain


def _modal_transient(
    rng: np.random.Generator,
    sr: int,
    duration: float,
    modes: list[tuple[float, float, float]],
    noise_amp: float,
    noise_decay: float,
    hp_hz: float,
    lp_hz: float,
    attack_ms: float = 0.85,
    pitch_drop: float = 0.10,
) -> np.ndarray:
    """Dry damped modal resonance + matte band-shaped impact burst."""
    n = max(32, int(round(duration * sr)))
    t = np.arange(n, dtype=np.float64) / sr
    modal = np.zeros(n, dtype=np.float64)
    for freq, amp, decay in modes:
        phase = rng.uniform(0.0, 2.0 * np.pi)
        inst_phase = 2.0 * np.pi * freq * t + pitch_drop * np.exp(-t / 0.0014) + phase
        modal += amp * np.sin(inst_phase) * np.exp(-t / decay)

    burst = rng.standard_normal(n) * np.exp(-t / noise_decay)
    burst = _band_shape_fft(burst, sr, hp_hz=hp_hz, lp_hz=lp_hz, order=2.0)
    b_peak = float(np.max(np.abs(burst)))
    if b_peak > 1e-12:
        burst /= b_peak
    m_peak = float(np.max(np.abs(modal)))
    if m_peak > 1e-12:
        modal /= m_peak

    out = _band_shape_fft(modal + noise_amp * burst, sr, hp_hz=max(40.0, hp_hz * 0.65), lp_hz=lp_hz * 1.15, order=2.0)
    return _edge_fade(out, sr, attack_ms=attack_ms, release_ms=min(10.0, duration * 350.0))


def build_latch_standard(sr: int = RATE) -> np.ndarray:
    """Crisp composite bayonet collar lock detent (~0.16 s, peak -18.5 dBFS)."""
    rng = np.random.default_rng(2026121101)
    buf = np.zeros(int(round(0.16 * sr)), dtype=np.float64)

    # 1. Pre-seat composite ring touch
    pre = _modal_transient(
        rng, sr, 0.028,
        modes=[(420.0, 0.55, 0.0050), (1180.0, 0.65, 0.0038), (2260.0, 0.35, 0.0024)],
        noise_amp=0.85, noise_decay=0.0030, hp_hz=260.0, lp_hz=3800.0, attack_ms=0.9,
    )
    _add_at(buf, pre, 0.004, -27.5, sr)

    # 2. Primary bayonet detent click
    lock = _modal_transient(
        rng, sr, 0.045,
        modes=[
            (310.0, 0.52, 0.0095),
            (780.0, 0.68, 0.0065),
            (1540.0, 0.78, 0.0046),
            (2420.0, 0.55, 0.0032),
            (3380.0, 0.28, 0.0020),
        ],
        noise_amp=0.90, noise_decay=0.0028, hp_hz=180.0, lp_hz=4400.0, attack_ms=0.75,
    )
    _add_at(buf, lock, 0.022, -18.5, sr)

    # 3. Secondary locking-lug settle
    lug = _modal_transient(
        rng, sr, 0.036,
        modes=[(620.0, 0.45, 0.0060), (1790.0, 0.62, 0.0036), (2890.0, 0.34, 0.0022)],
        noise_amp=0.75, noise_decay=0.0022, hp_hz=320.0, lp_hz=4100.0, attack_ms=0.8,
    )
    _add_at(buf, lug, 0.036, -24.0, sr)

    # 4. Subtle muted collar seal-ring seat
    seat = _modal_transient(
        rng, sr, 0.055,
        modes=[(215.0, 0.75, 0.0140), (490.0, 0.48, 0.0090), (1050.0, 0.25, 0.0050)],
        noise_amp=0.45, noise_decay=0.0055, hp_hz=110.0, lp_hz=2200.0, attack_ms=1.8,
    )
    _add_at(buf, seat, 0.062, -26.5, sr)

    return _edge_fade(_normalize_dbfs(buf, -18.5), sr, attack_ms=0.8, release_ms=14.0)


def build_latch_heavy(sr: int = RATE) -> np.ndarray:
    """Weighty armored steel bayonet cam-lock (~0.21 s, peak -17.0 dBFS)."""
    rng = np.random.default_rng(2026121102)
    buf = np.zeros(int(round(0.21 * sr)), dtype=np.float64)

    # 1. Heavy collar flange alignment thud
    flange = _modal_transient(
        rng, sr, 0.042,
        modes=[(175.0, 0.80, 0.0110), (410.0, 0.65, 0.0072), (890.0, 0.42, 0.0045)],
        noise_amp=0.70, noise_decay=0.0042, hp_hz=90.0, lp_hz=2600.0, attack_ms=1.2,
    )
    _add_at(buf, flange, 0.005, -24.5, sr)

    # 2. Primary heavy steel cam-lock detent
    clunk = _modal_transient(
        rng, sr, 0.065,
        modes=[
            (155.0, 0.85, 0.0160),
            (325.0, 0.78, 0.0115),
            (690.0, 0.68, 0.0075),
            (1320.0, 0.56, 0.0052),
            (2180.0, 0.34, 0.0032),
        ],
        noise_amp=0.82, noise_decay=0.0038, hp_hz=85.0, lp_hz=3500.0, attack_ms=0.95, pitch_drop=0.14,
    )
    _add_at(buf, clunk, 0.028, -17.0, sr)

    # 3. Secondary locking bolt engage (+22 ms)
    bolt = _modal_transient(
        rng, sr, 0.048,
        modes=[(260.0, 0.62, 0.0105), (940.0, 0.64, 0.0056), (1760.0, 0.44, 0.0034)],
        noise_amp=0.72, noise_decay=0.0030, hp_hz=140.0, lp_hz=3400.0, attack_ms=0.9,
    )
    _add_at(buf, bolt, 0.050, -21.0, sr)

    # 4. Damped gorget plate resonance settle
    plate = _modal_transient(
        rng, sr, 0.075,
        modes=[(135.0, 0.82, 0.0200), (290.0, 0.54, 0.0130), (620.0, 0.24, 0.0070)],
        noise_amp=0.35, noise_decay=0.0065, hp_hz=75.0, lp_hz=1600.0, attack_ms=2.2,
    )
    _add_at(buf, plate, 0.082, -25.0, sr)

    return _edge_fade(_normalize_dbfs(buf, -17.0), sr, attack_ms=0.8, release_ms=18.0)


def build_latch_sleek(sr: int = RATE) -> np.ndarray:
    """Tight precision titanium/carbon recon latch (~0.13 s, peak -19.5 dBFS)."""
    rng = np.random.default_rng(2026121103)
    buf = np.zeros(int(round(0.13 * sr)), dtype=np.float64)

    # 1. Crisp primary magnetic/titanium snap
    snap = _modal_transient(
        rng, sr, 0.034,
        modes=[
            (920.0, 0.42, 0.0048),
            (1760.0, 0.72, 0.0040),
            (2680.0, 0.70, 0.0032),
            (3740.0, 0.46, 0.0024),
            (4620.0, 0.22, 0.0016),
        ],
        noise_amp=0.88, noise_decay=0.0020, hp_hz=420.0, lp_hz=5200.0, attack_ms=0.60, pitch_drop=0.07,
    )
    _add_at(buf, snap, 0.010, -19.5, sr)

    # 2. Micro catch confirm (+11 ms)
    confirm = _modal_transient(
        rng, sr, 0.026,
        modes=[(2140.0, 0.60, 0.0028), (3320.0, 0.45, 0.0020), (4380.0, 0.24, 0.0014)],
        noise_amp=0.72, noise_decay=0.0018, hp_hz=600.0, lp_hz=5000.0, attack_ms=0.65,
    )
    _add_at(buf, confirm, 0.021, -25.5, sr)

    # 3. Light carbon shell settle
    shell = _modal_transient(
        rng, sr, 0.036,
        modes=[(480.0, 0.55, 0.0065), (1240.0, 0.42, 0.0040)],
        noise_amp=0.40, noise_decay=0.0032, hp_hz=260.0, lp_hz=2900.0, attack_ms=1.1,
    )
    _add_at(buf, shell, 0.044, -29.0, sr)

    return _edge_fade(_normalize_dbfs(buf, -19.5), sr, attack_ms=0.6, release_ms=12.0)


def build_gasket_hiss(sr: int = RATE) -> np.ndarray:
    """Subtle pneumatic pressure-equalize hiss (~0.45 s, peak -17.5 dBFS)."""
    rng = np.random.default_rng(2026121104)
    duration = 0.45
    n = int(round(duration * sr))
    t = np.arange(n, dtype=np.float64) / sr

    # Initial soft elastomer seal unseat click (first 24 ms)
    unseat = _modal_transient(
        rng, sr, 0.034,
        modes=[(240.0, 0.65, 0.0085), (560.0, 0.50, 0.0055), (1380.0, 0.30, 0.0032)],
        noise_amp=0.75, noise_decay=0.0040, hp_hz=150.0, lp_hz=2800.0, attack_ms=1.5, pitch_drop=-0.12,
    )

    # Multi-band crossfaded airflow hiss: starts crisp/airy around 3.1 kHz as seal cracks,
    # settles smoothly downward toward 1.3 kHz as pressure differential equalizes.
    raw = rng.standard_normal(n)
    band_hi = _resonant_band_fft(raw, sr, center_hz=3200.0, q=1.5)
    band_mid = _resonant_band_fft(raw, sr, center_hz=2050.0, q=1.3)
    band_lo = _resonant_band_fft(raw, sr, center_hz=1220.0, q=1.2)
    bed = _band_shape_fft(raw, sr, hp_hz=680.0, lp_hz=4800.0, order=2.0)

    for arr in (band_hi, band_mid, band_lo, bed):
        p = float(np.max(np.abs(arr)))
        if p > 1e-12:
            arr /= p

    # Smooth pressure-decay envelope: quick valve-crack swell, steady exhale, soft exponential taper
    u = np.clip((t - 0.010) / (duration - 0.010), 0.0, 1.0)
    attack = np.clip((t - 0.008) / 0.024, 0.0, 1.0)
    attack = attack * attack * (3.0 - 2.0 * attack)
    decay = np.exp(-3.4 * u) * (1.0 - 0.25 * u * u)
    # Very gentle natural micro-turbulence (~14 Hz / 27 Hz), never choppy
    turb = 1.0 + 0.06 * np.sin(2.0 * np.pi * 14.5 * t) + 0.04 * np.sin(2.0 * np.pi * 27.0 * t + 1.1)
    env = attack * decay * turb

    w_hi = np.exp(-5.0 * u)
    w_mid = np.sin(np.pi * np.clip(u * 1.15, 0.0, 1.0)) * np.exp(-1.2 * u)
    w_lo = (1.0 - np.exp(-4.5 * u)) * np.exp(-1.5 * u)

    hiss = env * (0.48 * w_hi * band_hi + 0.44 * w_mid * band_mid + 0.36 * w_lo * band_lo + 0.24 * bed)
    hiss = _band_shape_fft(hiss, sr, hp_hz=420.0, lp_hz=5000.0, order=2.0)

    buf = np.zeros(n, dtype=np.float64)
    _add_at(buf, unseat, 0.003, -23.5, sr)
    _add_at(buf, hiss, 0.000, -17.5, sr)
    return _edge_fade(_normalize_dbfs(buf, -17.5), sr, attack_ms=1.5, release_ms=42.0)


def build_gasket_pop(sr: int = RATE) -> np.ndarray:
    """Soft dry rubber gasket release pop (~0.18 s, peak -19.5 dBFS)."""
    rng = np.random.default_rng(2026121105)
    duration = 0.18
    n = int(round(duration * sr))
    buf = np.zeros(n, dtype=np.float64)

    # 1. Soft rubber-collar peel/unstick (subtle upward pitch chirp 185 -> 440 Hz over 18 ms)
    m_n = int(round(0.055 * sr))
    mt = np.arange(m_n, dtype=np.float64) / sr
    freq = 185.0 + 255.0 * (1.0 - np.exp(-mt / 0.0095))
    phase = 2.0 * np.pi * np.cumsum(freq) / sr
    pop_body = np.sin(phase) * np.exp(-mt / 0.0110) * (1.0 - np.exp(-mt / 0.0022))
    pop_body += 0.38 * np.sin(2.0 * phase + 0.5) * np.exp(-mt / 0.0065)
    pop_body = _band_shape_fft(pop_body, sr, hp_hz=120.0, lp_hz=1850.0, order=2.0)
    _add_at(buf, _edge_fade(pop_body, sr, attack_ms=1.6, release_ms=12.0), 0.014, -19.5, sr)

    # 2. Tiny muffled silicone lip release puff (dry, very brief, no hiss tail)
    puff_n = int(round(0.085 * sr))
    pt = np.arange(puff_n, dtype=np.float64) / sr
    puff = rng.standard_normal(puff_n)
    puff = _band_shape_fft(puff, sr, hp_hz=280.0, lp_hz=2200.0, order=2.0)
    puff *= np.sin(np.pi * np.clip(pt / 0.045, 0.0, 1.0)) * np.exp(-pt / 0.020)
    _add_at(buf, _edge_fade(puff, sr, attack_ms=2.0, release_ms=16.0), 0.022, -25.0, sr)

    # 3. Gentle collar rim separation contact (+48 ms)
    rim = _modal_transient(
        rng, sr, 0.045,
        modes=[(340.0, 0.60, 0.0080), (760.0, 0.45, 0.0050)],
        noise_amp=0.55, noise_decay=0.0045, hp_hz=180.0, lp_hz=2400.0, attack_ms=2.0,
    )
    _add_at(buf, rim, 0.064, -28.0, sr)

    return _edge_fade(_normalize_dbfs(buf, -19.5), sr, attack_ms=1.5, release_ms=24.0)


def build_carabiner_rattle_soft(sr: int = RATE) -> np.ndarray:
    """Ultra-subtle nylon strap creak + dull polycarbonate graze (~0.24 s, peak -22.0 dBFS)."""
    rng = np.random.default_rng(2026121106)
    duration = 0.24
    n = int(round(duration * sr))
    buf = np.zeros(n, dtype=np.float64)

    # 1. Soft braided nylon webbing friction rub (0.01..0.18 s)
    rub_n = int(round(0.17 * sr))
    rt = np.arange(rub_n, dtype=np.float64) / sr
    rub = rng.standard_normal(rub_n)
    rub = _band_shape_fft(rub, sr, hp_hz=460.0, lp_hz=1950.0, order=2.0)
    # Gentle cloth/webbing cadence envelope (two soft swells)
    rub_env = (
        0.65 * np.exp(-((rt - 0.042) / 0.026) ** 2)
        + 0.85 * np.exp(-((rt - 0.105) / 0.032) ** 2)
    )
    rub *= rub_env
    _add_at(buf, _edge_fade(rub, sr, attack_ms=6.0, release_ms=22.0), 0.012, -26.5, sr)

    # 2. Dull matte polycarbonate helmet shell graze against padded suit hip
    graze = _modal_transient(
        rng, sr, 0.055,
        modes=[(265.0, 0.72, 0.0110), (540.0, 0.52, 0.0070), (1080.0, 0.24, 0.0040)],
        noise_amp=0.65, noise_decay=0.0065, hp_hz=140.0, lp_hz=1900.0, attack_ms=2.4,
    )
    _add_at(buf, graze, 0.068, -22.0, sr)

    # 3. Whisper-soft anodized D-ring/gate micro shift (+48 ms after graze)
    shift = _modal_transient(
        rng, sr, 0.032,
        modes=[(1320.0, 0.45, 0.0042), (2280.0, 0.40, 0.0028)],
        noise_amp=0.55, noise_decay=0.0025, hp_hz=450.0, lp_hz=3200.0, attack_ms=1.2,
    )
    _add_at(buf, shift, 0.116, -29.0, sr)

    return _edge_fade(_normalize_dbfs(buf, -22.0), sr, attack_ms=2.0, release_ms=28.0)


def build_carabiner_settle_tap(sr: int = RATE) -> np.ndarray:
    """Muted padded-hip settle tap after drop / stop (~0.20 s, peak -20.5 dBFS)."""
    rng = np.random.default_rng(2026121107)
    duration = 0.20
    n = int(round(duration * sr))
    buf = np.zeros(n, dtype=np.float64)

    # 1. Primary muted polycarbonate tap against padded spacesuit thigh/hip
    tap = _modal_transient(
        rng, sr, 0.062,
        modes=[
            (205.0, 0.82, 0.0135),
            (465.0, 0.64, 0.0082),
            (920.0, 0.34, 0.0046),
            (1580.0, 0.18, 0.0028),
        ],
        noise_amp=0.58, noise_decay=0.0050, hp_hz=110.0, lp_hz=2100.0, attack_ms=1.8, pitch_drop=0.08,
    )
    _add_at(buf, tap, 0.012, -20.5, sr)

    # 2. Short webbing tension check rustle
    web_n = int(round(0.095 * sr))
    wt = np.arange(web_n, dtype=np.float64) / sr
    web = _band_shape_fft(rng.standard_normal(web_n), sr, hp_hz=420.0, lp_hz=2050.0, order=2.0)
    web *= np.exp(-((wt - 0.030) / 0.022) ** 2)
    _add_at(buf, _edge_fade(web, sr, attack_ms=4.0, release_ms=16.0), 0.026, -27.0, sr)

    # 3. Very subtle damped secondary settle brush (+64 ms)
    rebound = _modal_transient(
        rng, sr, 0.048,
        modes=[(240.0, 0.70, 0.0100), (540.0, 0.42, 0.0060), (1460.0, 0.22, 0.0030)],
        noise_amp=0.48, noise_decay=0.0042, hp_hz=140.0, lp_hz=2200.0, attack_ms=2.0,
    )
    _add_at(buf, rebound, 0.076, -26.5, sr)

    return _edge_fade(_normalize_dbfs(buf, -20.5), sr, attack_ms=1.5, release_ms=22.0)


def build_carabiner_gate_tink(sr: int = RATE) -> np.ndarray:
    """Light steel wire-gate snap / empty recoil (~0.14 s, peak -21.0 dBFS)."""
    rng = np.random.default_rng(2026121108)
    duration = 0.14
    n = int(round(duration * sr))
    buf = np.zeros(n, dtype=np.float64)

    # 1. Primary spring-loaded wire gate closing onto anodized nose
    tink = _modal_transient(
        rng, sr, 0.038,
        modes=[
            (1180.0, 0.36, 0.0052),
            (1960.0, 0.72, 0.0046),
            (2780.0, 0.65, 0.0038),
            (3840.0, 0.42, 0.0026),
            (4720.0, 0.18, 0.0018),
        ],
        noise_amp=0.82, noise_decay=0.0020, hp_hz=450.0, lp_hz=4900.0, attack_ms=0.65, pitch_drop=0.06,
    )
    _add_at(buf, tink, 0.008, -21.0, sr)

    # 2. Micro wire-gate bounce settle (+10 ms)
    bounce = _modal_transient(
        rng, sr, 0.026,
        modes=[(2360.0, 0.56, 0.0032), (3520.0, 0.36, 0.0022)],
        noise_amp=0.68, noise_decay=0.0018, hp_hz=550.0, lp_hz=4600.0, attack_ms=0.70,
    )
    _add_at(buf, bounce, 0.018, -28.0, sr)

    # 3. Soft empty carabiner resting against belt webbing (+46 ms)
    rest = _modal_transient(
        rng, sr, 0.042,
        modes=[(680.0, 0.50, 0.0065), (1540.0, 0.35, 0.0038)],
        noise_amp=0.55, noise_decay=0.0038, hp_hz=280.0, lp_hz=2800.0, attack_ms=1.5,
    )
    _add_at(buf, rest, 0.054, -30.5, sr)

    return _edge_fade(_normalize_dbfs(buf, -21.0), sr, attack_ms=0.6, release_ms=14.0)


STEMS = [
    ("helmet_latch_standard.wav", build_latch_standard),
    ("helmet_latch_heavy.wav", build_latch_heavy),
    ("helmet_latch_sleek.wav", build_latch_sleek),
    ("helmet_gasket_hiss.wav", build_gasket_hiss),
    ("helmet_gasket_pop.wav", build_gasket_pop),
    ("carabiner_rattle_soft.wav", build_carabiner_rattle_soft),
    ("carabiner_settle_tap.wav", build_carabiner_settle_tap),
    ("carabiner_gate_tink.wav", build_carabiner_gate_tink),
]


def verify_wav(path: Path) -> dict[str, object]:
    with wave.open(str(path), "rb") as w:
        ch, sw, sr, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(n)
    if (ch, sw, sr) != (1, 2, RATE) or n <= 0:
        raise ValueError(f"{path.name}: invalid format {(ch, sw, sr, n)}")
    samples = np.frombuffer(raw, "<i2").astype(np.float64) / 32767.0
    if not np.isfinite(samples).all():
        raise ValueError(f"{path.name}: non-finite samples")
    peak = float(np.max(np.abs(samples)))
    if peak <= 0.0 or peak >= 0.99:
        raise ValueError(f"{path.name}: invalid peak {peak:.4f}")
    rms = float(np.sqrt(np.mean(samples * samples)))
    return {
        "file": path.name,
        "bytes": path.stat().st_size,
        "samples": n,
        "durationSeconds": round(n / sr, 4),
        "peakDbfs": round(20.0 * np.log10(peak + 1e-12), 2),
        "rmsDbfs": round(20.0 * np.log10(rms + 1e-12), 2),
        "dcOffset": round(float(np.mean(samples)), 6),
        "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
    }


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=DIST_SOUND, help="Target output directory for WAV stems")
    parser.add_argument("--report", type=Path, default=None, help="Optional JSON report path")
    parser.add_argument("--check", action="store_true", help="Verify existing stems match deterministic synthesis")
    args = parser.parse_args()

    out_dir = args.output.resolve()
    entries = []
    for name, builder in STEMS:
        samples = builder(RATE)
        target = out_dir / name
        if args.check:
            if not target.is_file():
                raise SystemExit(f"Missing stem: {target}")
            expected = np.rint(samples * 32767.0).astype("<i2")
            with wave.open(str(target), "rb") as w:
                actual = np.frombuffer(w.readframes(w.getnframes()), "<i2")
            if not np.array_equal(actual, expected):
                raise SystemExit(f"Stale stem: {target}")
        else:
            write_wav(target, samples, RATE)
        info = verify_wav(target)
        entries.append(info)
        print(
            f"{info['file']:28s} {info['durationSeconds']:5.3f}s  "
            f"{info['bytes']:6d}B  peak={info['peakDbfs']:6.2f} dBFS  "
            f"rms={info['rmsDbfs']:6.2f} dBFS  dc={info['dcOffset']:+.6f}"
        )

    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(entries, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
