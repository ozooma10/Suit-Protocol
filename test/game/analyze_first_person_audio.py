"""Match shipped cues in retained 48 kHz stereo process-loopback recordings.

Requires numpy/scipy. Scores establish recorded output, not subjective mix quality.
The early seal window avoids matching the shared hiss inside the unseal asset.
"""
import argparse
import json
from pathlib import Path

import numpy as np
from scipy.io import wavfile
from scipy.signal import correlate, resample_poly


def match(signal, asset, offset=0.0):
    rate, data = wavfile.read(asset)
    assert rate == 48000
    data = data[round(offset * rate):]
    template = resample_poly(data.astype(float).mean(axis=1), 1, 6)
    template -= template.mean()
    correlation = correlate(signal, template, "valid", method="fft")
    power = correlate(signal * signal, np.ones(len(template)), "valid", method="fft")
    score = correlation / np.sqrt(np.maximum(power, 1e-12) * np.sum(template * template))
    index = int(np.argmax(score))
    return {"correlation": float(score[index]), "captureSeconds": index / 8000,
            "assetOffsetSeconds": offset}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("--label", default="baseline")
    args = parser.parse_args()
    assets = Path(__file__).resolve().parents[2] / "dist/Sound/OSF/SuitProtocol"
    results = []
    for recording in sorted((args.run / "recordings").glob(f"*{args.label}*")):
        metadata = json.loads((recording / "recording.json").read_text())
        audio = np.fromfile(recording / "audio.pcm", "<i2").reshape(-1, 2)
        signal = resample_poly(audio.astype(float).mean(axis=1), 1, 6)
        matches = {name: match(signal[:48000] if name == "seal" else signal, assets / (name + ".wav"))
                   for name in ("seal", "unseal")}
        if args.label != "baseline":
            for name in ("air_a", "air_b"):
                matches[name] = match(signal, assets / (name + ".wav"))
            # Test the added tail alone, after the old unseal recording ends.
            matches["release_tail"] = match(signal, assets / "release.wav", 1.55)
        results.append({"recording": recording.name, "matches": matches,
                        "completed": metadata["completed"], "audio": metadata["audio"]})
    output = json.dumps(results, indent=2)
    (args.run / (args.label + "-audio-matches.json")).write_text(output + "\n")
    print(output)
