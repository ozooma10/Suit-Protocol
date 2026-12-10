"""Synthesize subtle, dry, reproducible micro-foley WAV stems for Suit Protocol.

Produces mono, 48 kHz, 16-bit PCM WAV stems under dist/Sound/OSF/SuitProtocol/:
- helmet_latch_standard.wav : crisp composite bayonet collar detent click (~0.22 s)
- helmet_latch_heavy.wav    : weighty armored collar cam-lock clunk + dual bolt (~0.32 s)
- helmet_latch_sleek.wav    : agile precision titanium/carbon micro-servo latch (~0.18 s)
- helmet_gasket_hiss.wav    : pressurized suit-seal purge sweep (~0.68 s)
- helmet_gasket_pop.wav     : warm dry rubber gasket suction unseat pop (~0.24 s)
- helmet_seal_pressurize.wav: enclosed-visor cavity bloom + pressure equalize (~0.55 s)
- carabiner_rattle_soft.wav : crisp hip gear tap + nylon strap shift (~0.28 s)
- carabiner_settle_tap.wav  : padded-hip polycarbonate double-tap settle (~0.24 s)
- carabiner_gate_tink.wav   : bright steel wire-gate snap / empty recoil (~0.18 s)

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
    """Crisp aerospace composite bayonet collar lock (~0.22 s, peak -9.0 dBFS)."""
    rng = np.random.default_rng(2026121101)
    buf = np.zeros(int(round(0.22 * sr)), dtype=np.float64)

    # 1. Pre-seat composite ring alignment touch
    pre = _modal_transient(
        rng, sr, 0.036,
        modes=[(420.0, 0.58, 0.0070), (1180.0, 0.72, 0.0052), (2260.0, 0.42, 0.0032)],
        noise_amp=0.85, noise_decay=0.0036, hp_hz=240.0, lp_hz=4200.0, attack_ms=0.8,
    )
    _add_at(buf, pre, 0.004, -15.5, sr)

    # 2. Primary bayonet detent click-clack
    lock = _modal_transient(
        rng, sr, 0.064,
        modes=[
            (310.0, 0.60, 0.0140),
            (780.0, 0.76, 0.0095),
            (1540.0, 0.85, 0.0068),
            (2420.0, 0.62, 0.0044),
            (3480.0, 0.34, 0.0028),
        ],
        noise_amp=0.92, noise_decay=0.0038, hp_hz=170.0, lp_hz=4800.0, attack_ms=0.65,
    )
    _add_at(buf, lock, 0.024, -9.0, sr)

    # 3. Secondary locking-lug snap (+22 ms)
    lug = _modal_transient(
        rng, sr, 0.048,
        modes=[(640.0, 0.52, 0.0085), (1820.0, 0.72, 0.0054), (2940.0, 0.42, 0.0030)],
        noise_amp=0.78, noise_decay=0.0030, hp_hz=300.0, lp_hz=4500.0, attack_ms=0.7,
    )
    _add_at(buf, lug, 0.046, -12.0, sr)

    # 4. Solid rubber/polymer collar ring seat thump
    seat = _modal_transient(
        rng, sr, 0.080,
        modes=[(205.0, 0.85, 0.0210), (470.0, 0.56, 0.0130), (1020.0, 0.30, 0.0070)],
        noise_amp=0.45, noise_decay=0.0070, hp_hz=95.0, lp_hz=2300.0, attack_ms=1.6,
    )
    _add_at(buf, seat, 0.082, -13.0, sr)

    return _edge_fade(_normalize_dbfs(buf, -9.0), sr, attack_ms=0.7, release_ms=18.0)


def build_latch_heavy(sr: int = RATE) -> np.ndarray:
    """Weighty armored titanium bayonet cam-lock + twin bolts (~0.32 s, peak -7.5 dBFS)."""
    rng = np.random.default_rng(2026121102)
    buf = np.zeros(int(round(0.32 * sr)), dtype=np.float64)

    # 1. Heavy armored gorget flange slam
    flange = _modal_transient(
        rng, sr, 0.068,
        modes=[(118.0, 0.90, 0.0220), (245.0, 0.78, 0.0145), (520.0, 0.54, 0.0085)],
        noise_amp=0.72, noise_decay=0.0060, hp_hz=65.0, lp_hz=2400.0, attack_ms=1.1, pitch_drop=0.18,
    )
    _add_at(buf, flange, 0.006, -11.5, sr)

    # 2. Primary heavy steel cam-lock CLUNK
    clunk = _modal_transient(
        rng, sr, 0.105,
        modes=[
            (108.0, 0.92, 0.0290),
            (230.0, 0.85, 0.0200),
            (480.0, 0.72, 0.0130),
            (980.0, 0.60, 0.0082),
            (1780.0, 0.38, 0.0046),
        ],
        noise_amp=0.84, noise_decay=0.0055, hp_hz=60.0, lp_hz=3200.0, attack_ms=0.85, pitch_drop=0.22,
    )
    _add_at(buf, clunk, 0.036, -7.5, sr)

    # 3. Heavy locking bolt #1 engage (+36 ms)
    bolt1 = _modal_transient(
        rng, sr, 0.072,
        modes=[(195.0, 0.74, 0.0160), (620.0, 0.70, 0.0095), (1440.0, 0.52, 0.0052)],
        noise_amp=0.76, noise_decay=0.0042, hp_hz=110.0, lp_hz=3400.0, attack_ms=0.8,
    )
    _add_at(buf, bolt1, 0.072, -10.0, sr)

    # 4. Heavy locking bolt #2 confirm (+76 ms) + damped titanium ring settle
    bolt2 = _modal_transient(
        rng, sr, 0.130,
        modes=[(126.0, 0.88, 0.0360), (285.0, 0.65, 0.0220), (740.0, 0.44, 0.0125), (1560.0, 0.28, 0.0065)],
        noise_amp=0.45, noise_decay=0.0085, hp_hz=65.0, lp_hz=2600.0, attack_ms=1.4,
    )
    _add_at(buf, bolt2, 0.114, -10.5, sr)

    return _edge_fade(_normalize_dbfs(buf, -7.5), sr, attack_ms=0.8, release_ms=26.0)


def build_latch_sleek(sr: int = RATE) -> np.ndarray:
    """Agile high-tech precision titanium/carbon recon latch (~0.18 s, peak -9.0 dBFS)."""
    rng = np.random.default_rng(2026121103)
    buf = np.zeros(int(round(0.18 * sr)), dtype=np.float64)

    # 1. Brief upward precision micro-servo/magnetic lock chirp (24 ms)
    c_n = int(round(0.030 * sr))
    ct = np.arange(c_n, dtype=np.float64) / sr
    c_freq = 1650.0 + 1850.0 * (ct / 0.030) ** 0.8
    c_phase = 2.0 * np.pi * np.cumsum(c_freq) / sr
    chirp = np.sin(c_phase) * np.sin(np.pi * np.clip(ct / 0.026, 0.0, 1.0)) * np.exp(-ct / 0.014)
    chirp = _band_shape_fft(chirp, sr, hp_hz=1200.0, lp_hz=5200.0, order=2.0)
    _add_at(buf, _edge_fade(chirp, sr, attack_ms=1.2, release_ms=6.0), 0.004, -14.5, sr)

    # 2. Crisp bright primary magnetic/titanium snap
    snap = _modal_transient(
        rng, sr, 0.048,
        modes=[
            (1180.0, 0.48, 0.0072),
            (2180.0, 0.82, 0.0062),
            (3240.0, 0.78, 0.0048),
            (4360.0, 0.56, 0.0034),
            (5480.0, 0.28, 0.0022),
        ],
        noise_amp=0.88, noise_decay=0.0026, hp_hz=550.0, lp_hz=6400.0, attack_ms=0.50, pitch_drop=0.05,
    )
    _add_at(buf, snap, 0.024, -9.0, sr)

    # 3. Tight twin-detent micro-snick confirm (+14 ms)
    confirm = _modal_transient(
        rng, sr, 0.036,
        modes=[(2640.0, 0.74, 0.0045), (3920.0, 0.58, 0.0032), (5180.0, 0.30, 0.0020)],
        noise_amp=0.72, noise_decay=0.0020, hp_hz=780.0, lp_hz=6200.0, attack_ms=0.50,
    )
    _add_at(buf, confirm, 0.038, -11.5, sr)

    # 4. Crisp light carbon shell settle
    shell = _modal_transient(
        rng, sr, 0.052,
        modes=[(640.0, 0.58, 0.0090), (1680.0, 0.48, 0.0055), (2880.0, 0.28, 0.0035)],
        noise_amp=0.40, noise_decay=0.0040, hp_hz=320.0, lp_hz=4200.0, attack_ms=1.0,
    )
    _add_at(buf, shell, 0.064, -15.5, sr)

    return _edge_fade(_normalize_dbfs(buf, -9.0), sr, attack_ms=0.5, release_ms=16.0)


def build_gasket_hiss(sr: int = RATE) -> np.ndarray:
    """Pressurized suit-seal depressurization purge sweep (~0.68 s, peak -7.5 dBFS)."""
    rng = np.random.default_rng(2026121104)
    duration = 0.68
    n = int(round(duration * sr))
    t = np.arange(n, dtype=np.float64) / sr

    # 1. Crisp pressurized collar valve crack (first 26 ms)
    unseat = _modal_transient(
        rng, sr, 0.044,
        modes=[(280.0, 0.72, 0.0110), (740.0, 0.64, 0.0072), (1860.0, 0.48, 0.0042)],
        noise_amp=0.82, noise_decay=0.0045, hp_hz=160.0, lp_hz=4200.0, attack_ms=1.0, pitch_drop=-0.16,
    )

    # 2. Multi-band sweeping airflow purge: crisp bright 3.6 kHz valve crack sweeping
    #    down through 2.2 kHz into a warm 1.05 kHz pressure-equalize tail.
    raw = rng.standard_normal(n)
    band_hi = _resonant_band_fft(raw, sr, center_hz=3600.0, q=1.35)
    band_mid = _resonant_band_fft(raw, sr, center_hz=2150.0, q=1.20)
    band_lo = _resonant_band_fft(raw, sr, center_hz=1120.0, q=1.10)
    bed = _band_shape_fft(raw, sr, hp_hz=620.0, lp_hz=5800.0, order=2.0)

    for arr in (band_hi, band_mid, band_lo, bed):
        p = float(np.max(np.abs(arr)))
        if p > 1e-12:
            arr /= p

    u = np.clip((t - 0.012) / (duration - 0.012), 0.0, 1.0)
    attack = np.clip((t - 0.008) / 0.022, 0.0, 1.0)
    attack = attack * attack * (3.0 - 2.0 * attack)
    # Fuller body sustain across first 0.25 s before clean exponential equalization taper
    decay = np.exp(-2.65 * u) * (1.0 - 0.22 * u * u)
    turb = 1.0 + 0.07 * np.sin(2.0 * np.pi * 13.5 * t) + 0.05 * np.sin(2.0 * np.pi * 24.5 * t + 0.9)
    env = attack * decay * turb

    w_hi = np.exp(-4.2 * u)
    w_mid = np.sin(np.pi * np.clip(u * 1.10, 0.0, 1.0)) * np.exp(-0.9 * u)
    w_lo = (1.0 - np.exp(-4.0 * u)) * np.exp(-1.1 * u)

    hiss = env * (0.55 * w_hi * band_hi + 0.52 * w_mid * band_mid + 0.44 * w_lo * band_lo + 0.34 * bed)
    hiss = _band_shape_fft(hiss, sr, hp_hz=380.0, lp_hz=5800.0, order=2.0)

    buf = np.zeros(n, dtype=np.float64)
    _add_at(buf, unseat, 0.004, -10.5, sr)
    _add_at(buf, hiss, 0.000, -7.5, sr)
    return _edge_fade(_normalize_dbfs(buf, -7.5), sr, attack_ms=1.2, release_ms=55.0)


def build_gasket_pop(sr: int = RATE) -> np.ndarray:
    """Warm dry hollow rubber gasket suction release pop (~0.24 s, peak -9.0 dBFS)."""
    rng = np.random.default_rng(2026121105)
    duration = 0.24
    n = int(round(duration * sr))
    buf = np.zeros(n, dtype=np.float64)

    # 1. Warm rubber-collar suction unstick (hollow upward chirp 145 -> 490 Hz over 22 ms)
    m_n = int(round(0.075 * sr))
    mt = np.arange(m_n, dtype=np.float64) / sr
    freq = 145.0 + 345.0 * (1.0 - np.exp(-mt / 0.0110))
    phase = 2.0 * np.pi * np.cumsum(freq) / sr
    pop_body = np.sin(phase) * np.exp(-mt / 0.0165) * (1.0 - np.exp(-mt / 0.0020))
    pop_body += 0.44 * np.sin(2.0 * phase + 0.45) * np.exp(-mt / 0.0095)
    pop_body = _band_shape_fft(pop_body, sr, hp_hz=95.0, lp_hz=1750.0, order=2.0)
    _add_at(buf, _edge_fade(pop_body, sr, attack_ms=1.4, release_ms=16.0), 0.014, -9.0, sr)

    # 2. Brief dry silicone lip separation thup (zero high-frequency hiss tail)
    puff_n = int(round(0.095 * sr))
    pt = np.arange(puff_n, dtype=np.float64) / sr
    puff = rng.standard_normal(puff_n)
    puff = _band_shape_fft(puff, sr, hp_hz=220.0, lp_hz=1650.0, order=2.0)
    puff *= np.sin(np.pi * np.clip(pt / 0.048, 0.0, 1.0)) * np.exp(-pt / 0.024)
    _add_at(buf, _edge_fade(puff, sr, attack_ms=2.0, release_ms=18.0), 0.024, -14.0, sr)

    # 3. Warm collar rim separation settle (+58 ms)
    rim = _modal_transient(
        rng, sr, 0.065,
        modes=[(260.0, 0.70, 0.0130), (590.0, 0.50, 0.0080)],
        noise_amp=0.50, noise_decay=0.0055, hp_hz=140.0, lp_hz=2100.0, attack_ms=1.8,
    )
    _add_at(buf, rim, 0.072, -15.0, sr)

    return _edge_fade(_normalize_dbfs(buf, -9.0), sr, attack_ms=1.4, release_ms=28.0)


def build_seal_pressurize(sr: int = RATE) -> np.ndarray:
    """Enclosed-visor cavity bloom + O2 equalization cue (~0.55 s, peak -8.5 dBFS).

    Plays on the player listener right as the helmet seats on the collar to deliver
    an unmistakable acoustic perspective shift into the sealed visor interior.
    """
    rng = np.random.default_rng(2026121109)
    duration = 0.55
    n = int(round(duration * sr))
    t = np.arange(n, dtype=np.float64) / sr
    buf = np.zeros(n, dtype=np.float64)

    # 1. Soft leading onset (~0.07 s) so the collar latch click cuts through cleanly,
    #    followed by a warm low-end enclosed helmet cavity bloom (82-180 Hz).
    c_n = int(round(0.26 * sr))
    ct = np.arange(c_n, dtype=np.float64) / sr
    c_freq = 162.0 - 74.0 * (1.0 - np.exp(-ct / 0.055))
    c_phase = 2.0 * np.pi * np.cumsum(c_freq) / sr
    c_env = np.sin(np.pi * np.clip(ct / 0.085, 0.0, 0.5)) * np.exp(-ct / 0.095)
    cavity = (np.sin(c_phase) + 0.36 * np.sin(1.5 * c_phase + 0.6)) * c_env
    cavity = _band_shape_fft(cavity, sr, hp_hz=55.0, lp_hz=320.0, order=2.0)
    _add_at(buf, _edge_fade(cavity, sr, attack_ms=14.0, release_ms=40.0), 0.055, -8.5, sr)

    # 2. Smooth enclosed air-equalization / circulation fan swell (0.09..0.48 s)
    eq_n = int(round(0.40 * sr))
    et = np.arange(eq_n, dtype=np.float64) / sr
    eu = et / 0.40
    raw = rng.standard_normal(eq_n)
    eq_lo = _resonant_band_fft(raw, sr, center_hz=360.0, q=1.5)
    eq_mid = _resonant_band_fft(raw, sr, center_hz=760.0, q=1.6)
    eq_air = _band_shape_fft(raw, sr, hp_hz=260.0, lp_hz=1750.0, order=2.0)
    for arr in (eq_lo, eq_mid, eq_air):
        p = float(np.max(np.abs(arr)))
        if p > 1e-12:
            arr /= p
    eq_env = np.sin(np.pi * np.clip(eu, 0.0, 1.0)) ** 1.35 * np.exp(-1.15 * eu)
    eq_sig = eq_env * ((1.0 - 0.5 * eu) * eq_lo * 0.55 + (0.3 + 0.7 * eu) * eq_mid * 0.48 + 0.25 * eq_air)
    eq_sig = _band_shape_fft(eq_sig, sr, hp_hz=180.0, lp_hz=1800.0, order=2.0)
    _add_at(buf, _edge_fade(eq_sig, sr, attack_ms=28.0, release_ms=65.0), 0.085, -13.5, sr)

    # 3. Clean mechanical pressure-nominal regulator tick at 0.36 s (tactile, not a sci-fi beep)
    reg_tick = _modal_transient(
        rng, sr, 0.042,
        modes=[(940.0, 0.55, 0.0085), (1920.0, 0.68, 0.0052), (3180.0, 0.35, 0.0030)],
        noise_amp=0.60, noise_decay=0.0028, hp_hz=420.0, lp_hz=4200.0, attack_ms=0.8,
    )
    _add_at(buf, reg_tick, 0.355, -14.5, sr)

    return _edge_fade(_normalize_dbfs(buf, -8.5), sr, attack_ms=8.0, release_ms=55.0)


def build_carabiner_rattle_soft(sr: int = RATE) -> np.ndarray:
    """Crisp hip gear tap + braided nylon strap shift (~0.28 s, peak -11.5 dBFS)."""
    rng = np.random.default_rng(2026121106)
    duration = 0.28
    n = int(round(duration * sr))
    buf = np.zeros(n, dtype=np.float64)

    # 1. Braided nylon webbing tension rub (0.01..0.20 s)
    rub_n = int(round(0.19 * sr))
    rt = np.arange(rub_n, dtype=np.float64) / sr
    rub = rng.standard_normal(rub_n)
    rub = _band_shape_fft(rub, sr, hp_hz=420.0, lp_hz=2300.0, order=2.0)
    rub_env = (
        0.72 * np.exp(-((rt - 0.045) / 0.028) ** 2)
        + 0.90 * np.exp(-((rt - 0.115) / 0.036) ** 2)
    )
    rub *= rub_env
    _add_at(buf, _edge_fade(rub, sr, attack_ms=5.0, release_ms=24.0), 0.012, -16.0, sr)

    # 2. Matte polycarbonate helmet shell graze against padded suit hip
    graze = _modal_transient(
        rng, sr, 0.070,
        modes=[(245.0, 0.80, 0.0150), (540.0, 0.62, 0.0095), (1180.0, 0.34, 0.0052)],
        noise_amp=0.68, noise_decay=0.0075, hp_hz=130.0, lp_hz=2400.0, attack_ms=2.0,
    )
    _add_at(buf, graze, 0.068, -11.5, sr)

    # 3. Crisp anodized carabiner D-ring / wire-gate micro chink (+50 ms)
    shift = _modal_transient(
        rng, sr, 0.046,
        modes=[(1480.0, 0.62, 0.0070), (2620.0, 0.58, 0.0046), (3940.0, 0.34, 0.0028)],
        noise_amp=0.60, noise_decay=0.0032, hp_hz=520.0, lp_hz=4600.0, attack_ms=0.9,
    )
    _add_at(buf, shift, 0.118, -13.5, sr)

    return _edge_fade(_normalize_dbfs(buf, -11.5), sr, attack_ms=1.8, release_ms=32.0)


def build_carabiner_settle_tap(sr: int = RATE) -> np.ndarray:
    """Clear padded-hip polycarbonate double-tap settle bounce (~0.24 s, peak -10.5 dBFS)."""
    rng = np.random.default_rng(2026121107)
    duration = 0.24
    n = int(round(duration * sr))
    buf = np.zeros(n, dtype=np.float64)

    # 1. Primary polycarbonate shell tap against padded spacesuit thigh/hip
    tap = _modal_transient(
        rng, sr, 0.078,
        modes=[
            (195.0, 0.88, 0.0175),
            (465.0, 0.72, 0.0110),
            (980.0, 0.44, 0.0062),
            (1780.0, 0.26, 0.0036),
        ],
        noise_amp=0.62, noise_decay=0.0058, hp_hz=100.0, lp_hz=2600.0, attack_ms=1.5, pitch_drop=0.10,
    )
    _add_at(buf, tap, 0.010, -10.5, sr)

    # 2. Short webbing tension check + carabiner settle click
    web_n = int(round(0.110 * sr))
    wt = np.arange(web_n, dtype=np.float64) / sr
    web = _band_shape_fft(rng.standard_normal(web_n), sr, hp_hz=400.0, lp_hz=2300.0, order=2.0)
    web *= np.exp(-((wt - 0.034) / 0.024) ** 2)
    _add_at(buf, _edge_fade(web, sr, attack_ms=3.5, release_ms=18.0), 0.024, -16.0, sr)

    # 3. Secondary damped hip rebound tap (+68 ms) + light clip ring
    rebound = _modal_transient(
        rng, sr, 0.064,
        modes=[(230.0, 0.74, 0.0135), (560.0, 0.50, 0.0080), (1680.0, 0.36, 0.0042)],
        noise_amp=0.52, noise_decay=0.0046, hp_hz=130.0, lp_hz=2800.0, attack_ms=1.6,
    )
    _add_at(buf, rebound, 0.078, -13.5, sr)

    return _edge_fade(_normalize_dbfs(buf, -10.5), sr, attack_ms=1.2, release_ms=26.0)


def build_carabiner_gate_tink(sr: int = RATE) -> np.ndarray:
    """Crisp spring-steel wire-gate snap / empty recoil (~0.18 s, peak -9.5 dBFS)."""
    rng = np.random.default_rng(2026121108)
    duration = 0.18
    n = int(round(duration * sr))
    buf = np.zeros(n, dtype=np.float64)

    # 1. Primary spring-loaded wire gate closing onto anodized carabiner nose
    tink = _modal_transient(
        rng, sr, 0.056,
        modes=[
            (1320.0, 0.44, 0.0080),
            (2180.0, 0.82, 0.0072),
            (3120.0, 0.74, 0.0056),
            (4260.0, 0.52, 0.0038),
            (5280.0, 0.24, 0.0024),
        ],
        noise_amp=0.84, noise_decay=0.0026, hp_hz=500.0, lp_hz=6000.0, attack_ms=0.55, pitch_drop=0.06,
    )
    _add_at(buf, tink, 0.008, -9.5, sr)

    # 2. Crisp wire-gate bounce settle (+13 ms)
    bounce = _modal_transient(
        rng, sr, 0.040,
        modes=[(2540.0, 0.68, 0.0052), (3760.0, 0.48, 0.0036)],
        noise_amp=0.70, noise_decay=0.0022, hp_hz=620.0, lp_hz=5600.0, attack_ms=0.60,
    )
    _add_at(buf, bounce, 0.021, -13.5, sr)

    # 3. Empty carabiner tapping softly against belt loop (+50 ms)
    rest = _modal_transient(
        rng, sr, 0.056,
        modes=[(740.0, 0.56, 0.0095), (1680.0, 0.44, 0.0055)],
        noise_amp=0.55, noise_decay=0.0045, hp_hz=280.0, lp_hz=3400.0, attack_ms=1.3,
    )
    _add_at(buf, rest, 0.058, -17.0, sr)

    return _edge_fade(_normalize_dbfs(buf, -9.5), sr, attack_ms=0.5, release_ms=18.0)


STEMS = [
    ("helmet_latch_standard.wav", build_latch_standard),
    ("helmet_latch_heavy.wav", build_latch_heavy),
    ("helmet_latch_sleek.wav", build_latch_sleek),
    ("helmet_gasket_hiss.wav", build_gasket_hiss),
    ("helmet_gasket_pop.wav", build_gasket_pop),
    ("helmet_seal_pressurize.wav", build_seal_pressurize),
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
