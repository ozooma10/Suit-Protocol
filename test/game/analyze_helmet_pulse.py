"""Measure brief colour changes in the stationary QASmoke pulse fixture.

Requires numpy/Pillow. Pixel restoration is evidence for this view, not a general
readability or perceptual acceptance test. Raw captures remain authoritative.
"""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw


def analyze(recording, threshold=0.15):
    metadata = json.loads((recording / "recording.json").read_text(encoding="utf-8-sig"))
    stamps = [json.loads(line) for line in (recording / "video-frames.jsonl").read_text().splitlines()]
    times = np.array([(x["qpc100ns"] - metadata["startQpc100ns"]) / 1e7 for x in stamps])
    width, height = metadata["video"]["width"], metadata["video"]["height"]
    raw = np.memmap(recording / "video.bgra", dtype=np.uint8, mode="r").reshape(-1, height, width, 4)
    assert len(raw) == len(times) and metadata["completed"]
    # Exclude HUD and borders; stationary world geometry occupies this region.
    rgb = np.array([frame[80:270, 150:490, :3].mean(axis=(0, 1))[::-1] for frame in raw])
    baseline = np.median(rgb[(times > 0.2) & (times < 0.8)], axis=0)
    end = np.median(rgb[times > times[-1] - 0.7], axis=0)
    shift = rgb[:, 2] - rgb[:, 0] - (baseline[2] - baseline[0])
    active = np.flatnonzero(shift > threshold)
    groups = np.split(active, np.where(np.diff(active) > 1)[0] + 1) if len(active) else []
    pulses = []
    for group in groups:
        if len(group) < 2:
            continue
        peak = int(group[np.argmax(shift[group])])
        pulses.append({"start": float(times[group[0]]), "end": float(times[group[-1]]),
                       "peakFrame": peak, "peakBlueMinusRedChange": float(shift[peak])})
    result = {"recording": recording.name, "threshold": threshold,
              "baselineRGB": baseline.tolist(), "restoredRGB": end.tolist(),
              "maxRestorationError": float(np.max(np.abs(end - baseline))), "pulses": pulses}
    sheet = Image.new("RGB", (width * 3, height + 26), (20, 20, 20))
    draw = ImageDraw.Draw(sheet)
    indices = [int(np.argmin(abs(times - 0.5))), pulses[0]["peakFrame"] if pulses else 0, len(raw) - 10]
    for col, (name, index) in enumerate(zip(("Before", "Peak", "After"), indices)):
        sheet.paste(Image.fromarray(np.asarray(raw[index, :, :, :3][:, :, ::-1])), (col * width, 26))
        draw.text((col * width + 10, 7), name, fill="white")
    sheet.save(recording / "pulse-review.png")
    (recording / "pulse-colour.json").write_text(json.dumps(result, indent=2) + "\n")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    args = parser.parse_args()
    results = [analyze(path) for path in sorted((args.run / "recordings").iterdir())
               if path.name.endswith(("-pulse-instant", "-pulse-same-form-isolation"))]
    print(json.dumps(results, indent=2))
    (args.run / "pulse-colour-results.json").write_text(json.dumps(results, indent=2) + "\n")
    assert results, "No stationary pulse recordings"
    assert all(len(r["pulses"]) == 2 and r["maxRestorationError"] < 0.15 for r in results), results
