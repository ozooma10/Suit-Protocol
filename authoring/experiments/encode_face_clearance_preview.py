"""Label and encode the four-panel face-clearance renders at quarter speed."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image, ImageDraw, ImageFont

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # shared authoring/ modules

from af_motion import ROOT
from asset_io import digest


def font(size, bold=False):
    return ImageFont.truetype('C:/Windows/Fonts/' + ('segoeuib.ttf' if bold else 'segoeui.ttf'), size)


def labelled(path, clip, frame, report=None):
    raw = Image.open(path).convert('RGB')
    if raw.size != (1280, 1080):
        raise ValueError(f'Unexpected render dimensions: {path}: {raw.size}')
    canvas = Image.new('RGB', (1280, 1260), '#111d28')
    canvas.paste(raw.crop((0, 0, 1280, 540)), (0, 114))
    canvas.paste(raw.crop((0, 540, 1280, 1080)), (0, 688))
    draw = ImageDraw.Draw(canvas)
    draw.text((22, 11), 'HELMET CLEARANCE  /  ' + clip['label'].upper(), font=font(29, True), fill='#eef4f7')
    labels = (report or {}).get('comparisonLabels', ['CURRENT', 'CANDIDATE'])
    full = (report or {}).get('presentation') == 'full-helmet'
    description = ('Small position/tilt changes; original entry path' if full else
                   'Head-relative rocking path + 8-degree tuck' if (report or {}).get('path') else
                   '8-degree head tuck + separate position/tilt curves')
    draw.text((22, 51), f'0.25x speed  |  source frame {frame:04.1f}  |  {description}',
              font=font(19), fill='#aebfcd')
    for y, variant, color in [(80, labels[0], '#d4dfe8'), (654, labels[1], '#7ce1c2')]:
        draw.text((22, y + 4), variant + '  /  FRONT', font=font(21, True), fill=color)
        draw.text((662, y + 4), variant + ('  /  SIDE' if full else '  /  SIDE CUTAWAY'), font=font(21, True), fill=color)
    draw.line((640, 80, 640, 1228), fill='#486070', width=2)
    footer = ('Full helmet + tinted visor + gloves | Base head; no character morphs | Offline preview' if full else
              'Base female head | Glass omitted; side cutaway | Red: extra intersections | Amber: also present when seated')
    draw.text((22, 1235), footer,
              font=font(18), fill='#e0a097')
    return canvas


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=ROOT / 'build/helmet-face-clearance-20261027')
    parser.add_argument('--ffmpeg', type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    if not out.is_relative_to(ROOT / 'build'):
        parser.error('--output must be within repository build directory')
    report = json.loads((out / 'report.json').read_text())
    rate = 30 * report['playbackSpeed'] / report['sampleStepFrames']
    hold_frames = round(.8 * rate)
    results, offset = [], 0.
    for clip in report['clips']:
        key = clip['key']
        frames = np.load(out / (key + '.npz'))['frames']
        paths = [out / 'mosaic' / key / f'{i:04d}.png' for i in range(len(frames))]
        for path in paths:
            if not path.is_file():
                raise FileNotFoundError(path)
        video = out / (key + '-clearance-slow.mp4')
        command = [str(args.ffmpeg), '-nostdin', '-v', 'error', '-y', '-f', 'rawvideo', '-pixel_format', 'rgb24',
                   '-video_size', '1280x1260', '-framerate', str(rate), '-i', 'pipe:0', '-an', '-c:v', 'libx264',
                   '-preset', 'fast', '-crf', '18', '-pix_fmt', 'yuv420p', '-r', '30', '-movflags', '+faststart', str(video)]
        process = subprocess.Popen(command, stdin=subprocess.PIPE)
        try:
            for i, (path, frame) in enumerate(zip(paths, frames)):
                image = labelled(path, clip, frame, report)
                pixels = image.tobytes()
                repeats = 1 + (hold_frames if i in (0, len(paths) - 1) else 0)
                for _ in range(repeats):
                    process.stdin.write(pixels)
                if abs(frame - (64 if key == 'lin' else 70 if key == 'heller' else 70)) < .01:
                    image.save(out / (key + '-clearance-preview.jpg'), quality=94)
        finally:
            process.stdin.close()
        if process.wait() != 0:
            raise RuntimeError(f'FFmpeg failed for {key}')
        duration = (len(paths) + 2 * hold_frames) / rate
        results.append(dict(key=key, path=str(video), startSeconds=offset, durationSeconds=duration,
                            frames=len(paths), sha256=digest(video)))
        offset += duration
    concat = out / 'preview-concat.txt'
    concat.write_text(''.join("file '" + Path(r['path']).as_posix().replace("'", "'\\''") + "'\n" for r in results))
    target = out / 'Helmet-Face-Clearance-Slow.mp4'
    subprocess.run([str(args.ffmpeg), '-nostdin', '-v', 'error', '-y', '-f', 'concat', '-safe', '0', '-i', str(concat),
                    '-c', 'copy', '-movflags', '+faststart', str(target)], check=True)
    # Decode the complete delivered file, so corrupt/truncated frames fail here.
    subprocess.run([str(args.ffmpeg), '-nostdin', '-v', 'error', '-xerror', '-i', str(target), '-f', 'null', '-'], check=True)
    receipt = dict(path=str(target), durationSeconds=offset, sha256=digest(target), clips=results,
                   audio=False, playbackSpeed=report['playbackSpeed'], fullyDecoded=True)
    (out / 'video-report.json').write_text(json.dumps(receipt, indent=2) + '\n')
    print(json.dumps(receipt, indent=2))


if __name__ == '__main__':
    main()
