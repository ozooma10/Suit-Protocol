#!/usr/bin/env python3
"""Assemble the Suit Protocol release trailer from raw captures + manifest.

Usage:
    python trailer/assemble_trailer.py --check
    python trailer/assemble_trailer.py --cards-only
    python trailer/assemble_trailer.py --draft
    python trailer/assemble_trailer.py
"""

from __future__ import annotations

import argparse
import json
import math
import os
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from PIL import Image, ImageDraw, ImageFont


TRAILER_DIR = Path(__file__).resolve().parent
DEFAULT_MANIFEST = TRAILER_DIR / "edit_manifest.json"


def hex_to_rgba(value: str, alpha: int = 255) -> tuple[int, int, int, int]:
    cleaned = value.lstrip("#")
    if len(cleaned) != 6:
        raise ValueError(f"Expected 6-digit hex color, got {value!r}")
    return (
        int(cleaned[0:2], 16),
        int(cleaned[2:4], 16),
        int(cleaned[4:6], 16),
        alpha,
    )


def find_executable(name: str) -> str | None:
    direct = shutil.which(name)
    if direct:
        return direct
    local_app = os.environ.get("LOCALAPPDATA")
    candidates: list[Path] = []
    if local_app:
        winget_root = Path(local_app) / "Microsoft" / "WinGet" / "Packages"
        if winget_root.exists():
            for pkg in winget_root.glob("*FFmpeg*"):
                candidates.extend(pkg.rglob(f"{name}.exe"))
        links = Path(local_app) / "Microsoft" / "WinGet" / "Links" / f"{name}.exe"
        candidates.append(links)
    for extra in (
        Path("C:/ffmpeg/bin") / f"{name}.exe",
        Path("C:/Tools/ffmpeg/bin") / f"{name}.exe",
    ):
        candidates.append(extra)
    for cand in candidates:
        if cand.is_file():
            return str(cand)
    return None


@dataclass
class ProbeInfo:
    duration: float
    width: int
    height: int
    fps: str
    has_audio: bool


def probe_media(ffprobe: str, path: Path) -> ProbeInfo:
    cmd = [
        ffprobe,
        "-v",
        "error",
        "-print_format",
        "json",
        "-show_format",
        "-show_streams",
        str(path),
    ]
    res = subprocess.run(cmd, capture_output=True, text=True, check=True)
    data = json.loads(res.stdout)
    duration = float(data.get("format", {}).get("duration", 0.0))
    width = 0
    height = 0
    fps = "?"
    has_audio = False
    for stream in data.get("streams", []):
        codec_type = stream.get("codec_type")
        if codec_type == "video" and width == 0:
            width = int(stream.get("width", 0))
            height = int(stream.get("height", 0))
            fps = stream.get("r_frame_rate", "?")
        elif codec_type == "audio":
            has_audio = True
    return ProbeInfo(
        duration=duration,
        width=width,
        height=height,
        fps=fps,
        has_audio=has_audio,
    )


def load_font(path: str, size: int) -> ImageFont.FreeTypeFont:
    font_path = Path(path)
    if font_path.is_file():
        return ImageFont.truetype(str(font_path), size=size)
    return ImageFont.truetype("arial.ttf", size=size)


def measure_tracked_text(
    draw: ImageDraw.ImageDraw,
    text: str,
    font: ImageFont.FreeTypeFont,
    tracking: int,
) -> tuple[int, int]:
    if not text:
        return (0, 0)
    total_w = 0
    max_h = 0
    for idx, ch in enumerate(text):
        bbox = draw.textbbox((0, 0), ch, font=font)
        ch_w = bbox[2] - bbox[0]
        ch_h = bbox[3] - bbox[1]
        advance = draw.textlength(ch, font=font)
        total_w += int(round(advance)) if idx < len(text) - 1 else max(int(round(advance)), ch_w)
        if idx < len(text) - 1:
            total_w += tracking
        max_h = max(max_h, ch_h)
    return (total_w, max_h)


def draw_tracked_text(
    draw: ImageDraw.ImageDraw,
    xy: tuple[float, float],
    text: str,
    font: ImageFont.FreeTypeFont,
    fill: tuple[int, int, int, int],
    tracking: int,
    anchor_center_x: bool = False,
) -> None:
    x, y = xy
    if anchor_center_x:
        total_w, _ = measure_tracked_text(draw, text, font, tracking)
        x -= total_w / 2.0
    cursor_x = x
    for idx, ch in enumerate(text):
        draw.text((cursor_x, y), ch, font=font, fill=fill)
        cursor_x += draw.textlength(ch, font=font)
        if idx < len(text) - 1:
            cursor_x += tracking


def make_vignette_background(
    width: int,
    height: int,
    edge_hex: str,
    center_hex: str,
) -> Image.Image:
    edge = hex_to_rgba(edge_hex)
    center = hex_to_rgba(center_hex)
    # Build a lightweight radial vignette at 1/4 res and smoothly upscale
    sw, sh = max(1, width // 4), max(1, height // 4)
    img = Image.new("RGBA", (sw, sh), edge)
    pixels = img.load()
    cx, cy = sw * 0.5, sh * 0.46
    max_r = math.hypot(sw * 0.62, sh * 0.68)
    for py in range(sh):
        dy = py - cy
        for px in range(sw):
            dx = px - cx
            t = min(1.0, math.hypot(dx, dy) / max_r)
            blend = (1.0 - t) ** 1.6
            r = int(round(edge[0] + (center[0] - edge[0]) * blend))
            g = int(round(edge[1] + (center[1] - edge[1]) * blend))
            b = int(round(edge[2] + (center[2] - edge[2]) * blend))
            pixels[px, py] = (r, g, b, 255)
    return img.resize((width, height), Image.Resampling.BICUBIC)


def render_callout_png(
    out_path: Path,
    width: int,
    height: int,
    style: dict[str, Any],
    title: str,
    subtitle: str,
) -> None:
    scale = height / 1080.0
    img = Image.new("RGBA", (width, height), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)

    title_font = load_font(style["font_display"], max(14, int(round(34 * scale))))
    sub_font = load_font(style["font_body"], max(12, int(round(25 * scale))))

    tracking = max(2, int(round(4 * scale)))
    title_w, _ = measure_tracked_text(draw, title, title_font, tracking)
    subtitle = (subtitle or "").strip()
    sub_w = int(round(draw.textlength(subtitle, font=sub_font))) if subtitle else 0
    content_w = max(title_w, sub_w)

    margin_x = int(round(92 * scale))
    bar_w = max(3, int(round(5 * scale)))
    # A callout without a subtitle is a compact single-line box
    box_h = int(round((98 if subtitle else 62) * scale))
    # style["callout_bottom_px"] (at 1080p scale) moves the lower-third, e.g. down into the
    # bottom letterbox bar of an ultrawide capture so it never covers the picture or HUD.
    box_y = height - int(round(float(style.get("callout_bottom_px", 88)) * scale)) - box_h
    pad_left = int(round(26 * scale))
    pad_after_text = int(round(54 * scale))
    fade_tail = int(round(130 * scale))
    solid_w = bar_w + pad_left + content_w + pad_after_text
    scrim_w = min(width - margin_x - int(round(40 * scale)), solid_w + fade_tail)

    # Smooth horizontal scrim: stays dark behind all text, fades softly past the right edge
    bg_rgb = hex_to_rgba(style["bg_hex"])
    scrim = Image.new("RGBA", (scrim_w, box_h), (0, 0, 0, 0))
    scrim_px = scrim.load()
    fade_start = max(1, min(solid_w, scrim_w - int(round(80 * scale))))
    for sx in range(scrim_w):
        if sx <= fade_start:
            frac = sx / max(1, fade_start)
            alpha = int(round(196 - 16 * frac))
        else:
            tail = (sx - fade_start) / max(1, scrim_w - fade_start)
            alpha = int(round(180 * ((1.0 - tail) ** 1.7)))
        for sy in range(box_h):
            scrim_px[sx, sy] = (bg_rgb[0], bg_rgb[1], bg_rgb[2], alpha)
    img.alpha_composite(scrim, (margin_x, box_y))

    # Crisp vertical Constellation amber accent bar
    accent = hex_to_rgba(style["accent_hex"], 250)
    draw.rectangle(
        [margin_x, box_y, margin_x + bar_w, box_y + box_h],
        fill=accent,
    )

    text_x = margin_x + bar_w + pad_left
    title_y = box_y + int(round(14 * scale))
    sub_y = box_y + int(round(56 * scale))

    # Subtle 1px dark shadow for legibility over bright planetary surfaces
    shadow = (10, 12, 11, 160)
    draw_tracked_text(draw, (text_x + 1, title_y + 1), title, title_font, shadow, tracking=tracking)
    if subtitle:
        draw.text((text_x + 1, sub_y + 1), subtitle, font=sub_font, fill=shadow)

    draw_tracked_text(
        draw,
        (text_x, title_y),
        title,
        title_font,
        hex_to_rgba(style["text_hex"], 252),
        tracking=tracking,
    )
    if subtitle:
        draw.text(
            (text_x, sub_y),
            subtitle,
            font=sub_font,
            fill=(222, 220, 212, 248),
        )

    out_path.parent.mkdir(parents=True, exist_ok=True)
    img.save(out_path)


def render_end_title_png(
    out_path: Path,
    width: int,
    height: int,
    style: dict[str, Any],
    title: str,
    subtitle: str,
) -> None:
    """Closing title laid over the last shot: same bar-and-text look as the callouts,
    larger, on a soft bottom gradient so the footage stays visible behind it."""
    scale = height / 1080.0
    img = Image.new("RGBA", (width, height), (0, 0, 0, 0))

    bg_rgb = hex_to_rgba(style["bg_hex"])
    grad_top = int(round(540 * scale))
    grad = Image.new("RGBA", (width, height - grad_top), (0, 0, 0, 0))
    grad_draw = ImageDraw.Draw(grad)
    for gy in range(height - grad_top):
        alpha = int(round(225 * (gy / max(1, height - grad_top - 1)) ** 1.3))
        grad_draw.line([(0, gy), (width, gy)], fill=(bg_rgb[0], bg_rgb[1], bg_rgb[2], alpha))
    img.alpha_composite(grad, (0, grad_top))
    draw = ImageDraw.Draw(img)

    title_font = load_font(style["font_display"], max(20, int(round(104 * scale))))
    try:
        title_font.set_variation_by_name("SemiBold")
    except (OSError, AttributeError):
        pass
    sub_font = load_font(style.get("font_body_bold", style["font_body"]), max(14, int(round(38 * scale))))
    subtitle = (subtitle or "").strip()

    margin_x = int(round(92 * scale))
    bar_w = max(3, int(round(7 * scale)))
    text_x = margin_x + bar_w + int(round(30 * scale))
    title_box = draw.textbbox((0, 0), title, font=title_font)
    title_h = title_box[3] - title_box[1]
    gap = int(round(26 * scale))
    sub_box = draw.textbbox((0, 0), subtitle, font=sub_font) if subtitle else (0, 0, 0, 0)
    block_h = title_h + ((gap + sub_box[3] - sub_box[1]) if subtitle else 0)
    block_bottom = height - int(round(float(style.get("callout_bottom_px", 88)) * scale))
    block_top = block_bottom - block_h

    draw.rectangle(
        [margin_x, block_top, margin_x + bar_w, block_bottom],
        fill=hex_to_rgba(style["accent_hex"], 250),
    )
    draw.text((text_x, block_top - title_box[1]), title, font=title_font, fill=hex_to_rgba(style["text_hex"], 255))
    if subtitle:
        draw.text(
            (text_x + int(round(2 * scale)), block_top + title_h + gap - sub_box[1]),
            subtitle,
            font=sub_font,
            fill=(222, 220, 212, 250),
        )

    out_path.parent.mkdir(parents=True, exist_ok=True)
    img.save(out_path)


def render_badge_png(
    out_path: Path,
    width: int,
    height: int,
    style: dict[str, Any],
    label: str,
    variant: str,
) -> None:
    scale = height / 1080.0
    img = Image.new("RGBA", (width, height), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)

    font = load_font(style["font_display"], max(14, int(round(30 * scale))))
    tracking = max(2, int(round(4 * scale)))
    text_w, _ = measure_tracked_text(draw, label, font, tracking)

    margin_x = int(round(88 * scale))
    margin_y = int(round(72 * scale))
    bar_w = max(3, int(round(5 * scale)))
    pad_x = int(round(22 * scale))
    box_h = int(round(56 * scale))
    box_w = bar_w + text_w + pad_x * 2

    bg = hex_to_rgba(style["bg_hex"], 205)
    accent_hex = style["accent_hex"] if variant == "mod" else style["vanilla_badge_hex"]
    accent = hex_to_rgba(accent_hex, 250)
    ink = hex_to_rgba(style["text_hex"], 250)

    draw.rectangle([margin_x, margin_y, margin_x + box_w, margin_y + box_h], fill=bg)
    draw.rectangle([margin_x, margin_y, margin_x + bar_w, margin_y + box_h], fill=accent)
    draw_tracked_text(
        draw,
        (margin_x + bar_w + pad_x, margin_y + int(round(13 * scale))),
        label,
        font,
        ink,
        tracking=tracking,
    )

    out_path.parent.mkdir(parents=True, exist_ok=True)
    img.save(out_path)


def render_title_cards(
    base_path: Path,
    reassurance_path: Path,
    width: int,
    height: int,
    style: dict[str, Any],
    seg: dict[str, Any],
) -> None:
    scale = height / 1080.0
    img = make_vignette_background(width, height, style["bg_hex"], style["bg_center_hex"])
    draw = ImageDraw.Draw(img, "RGBA")

    cx = width / 2.0
    accent = hex_to_rgba(style["accent_hex"], 255)
    text_col = hex_to_rgba(style["text_hex"], 255)
    muted_col = hex_to_rgba(style["muted_hex"], 235)

    # Pillars and reassurance lines are optional; keep whatever remains vertically centred
    pillars = (seg.get("pillars") or "").strip()
    r_line = (seg.get("reassurance") or "").strip()
    block_bottom = 743 if r_line else (570 if pillars else 506)
    y_off = int(round(max(0.0, 540 - (332 + block_bottom) / 2.0) * scale))

    # Top subtle hairline rule
    rule_w = int(round(92 * scale))
    rule_y = int(round(332 * scale)) + y_off
    draw.rectangle(
        [cx - rule_w / 2.0, rule_y, cx + rule_w / 2.0, rule_y + max(2, int(round(3 * scale)))],
        fill=accent,
    )

    headline_font = load_font(style["font_display"], max(28, int(round(92 * scale))))
    sub_font = load_font(style["font_display"], max(16, int(round(28 * scale))))
    pillars_font = load_font(style["font_body"], max(14, int(round(23 * scale))))

    draw_tracked_text(
        draw,
        (cx, int(round(366 * scale)) + y_off),
        seg["headline"],
        headline_font,
        text_col,
        tracking=max(4, int(round(16 * scale))),
        anchor_center_x=True,
    )
    draw_tracked_text(
        draw,
        (cx, int(round(478 * scale)) + y_off),
        seg["subhead"],
        sub_font,
        accent,
        tracking=max(3, int(round(8 * scale))),
        anchor_center_x=True,
    )
    if pillars:
        draw_tracked_text(
            draw,
            (cx, int(round(546 * scale)) + y_off),
            pillars,
            pillars_font,
            muted_col,
            tracking=max(1, int(round(2 * scale))),
            anchor_center_x=True,
        )

    base_path.parent.mkdir(parents=True, exist_ok=True)
    img.save(base_path)

    # Separate transparent overlay for the solo bottom reassurance line
    reassure_img = Image.new("RGBA", (width, height), (0, 0, 0, 0))
    rdraw = ImageDraw.Draw(reassure_img)
    r_font = load_font(style["font_body_bold"], max(15, int(round(27 * scale))))
    if r_line:
        r_w = rdraw.textlength(r_line, font=r_font)
        sep_w = int(round(420 * scale))
        sep_y = int(round(680 * scale)) + y_off
        rdraw.rectangle(
            [cx - sep_w / 2.0, sep_y, cx + sep_w / 2.0, sep_y + 1],
            fill=(84, 88, 79, 200),
        )
        rdraw.text(
            (cx - r_w / 2.0, int(round(716 * scale)) + y_off),
            r_line,
            font=r_font,
            fill=hex_to_rgba(style["text_hex"], 242),
        )
    reassure_img.save(reassurance_path)


def render_end_card(
    out_path: Path,
    width: int,
    height: int,
    style: dict[str, Any],
    seg: dict[str, Any],
) -> None:
    scale = height / 1080.0
    img = make_vignette_background(width, height, style["bg_hex"], style["bg_center_hex"])
    draw = ImageDraw.Draw(img, "RGBA")

    cx = width / 2.0
    accent = hex_to_rgba(style["accent_hex"], 255)
    text_col = hex_to_rgba(style["text_hex"], 255)
    muted_col = hex_to_rgba(style["muted_hex"], 235)

    headline_font = load_font(style["font_display"], max(24, int(round(64 * scale))))
    tag_font = load_font(style["font_display"], max(14, int(round(23 * scale))))
    req_label_font = load_font(style["font_display"], max(13, int(round(20 * scale))))
    req_font = load_font(style["font_body"], max(14, int(round(25 * scale))))
    footer_font = load_font(style["font_body_bold"], max(15, int(round(26 * scale))))

    draw_tracked_text(
        draw,
        (cx, int(round(258 * scale))),
        seg["headline"],
        headline_font,
        text_col,
        tracking=max(4, int(round(12 * scale))),
        anchor_center_x=True,
    )
    draw_tracked_text(
        draw,
        (cx, int(round(340 * scale))),
        seg["tag"],
        tag_font,
        accent,
        tracking=max(2, int(round(5 * scale))),
        anchor_center_x=True,
    )

    div_w = int(round(520 * scale))
    div_y = int(round(416 * scale))
    draw.rectangle(
        [cx - div_w / 2.0, div_y, cx + div_w / 2.0, div_y + 1],
        fill=(65, 68, 61, 255),
    )

    draw_tracked_text(
        draw,
        (cx, int(round(456 * scale))),
        "REQUIREMENTS",
        req_label_font,
        muted_col,
        tracking=max(2, int(round(6 * scale))),
        anchor_center_x=True,
    )

    reqs = seg.get("requirements", [])
    req_line = "   ·   ".join(reqs)
    req_w = draw.textlength(req_line, font=req_font)
    draw.text(
        (cx - req_w / 2.0, int(round(506 * scale))),
        req_line,
        font=req_font,
        fill=text_col,
    )

    footer = seg.get("footer", "")
    f_w = draw.textlength(footer, font=footer_font)
    draw.text(
        (cx - f_w / 2.0, int(round(698 * scale))),
        footer,
        font=footer_font,
        fill=accent,
    )

    out_path.parent.mkdir(parents=True, exist_ok=True)
    img.save(out_path)


def generate_all_cards(manifest: dict[str, Any], cards_dir: Path) -> dict[str, dict[str, Path]]:
    out = manifest["output"]
    width = int(out["width"])
    height = int(out["height"])
    style = manifest["style"]
    generated: dict[str, dict[str, Path]] = {}

    for seg in manifest["segments"]:
        seg_id = seg["id"]
        assets: dict[str, Path] = {}
        if seg["type"] == "card":
            kind = seg.get("card_kind")
            if kind == "title":
                base = cards_dir / f"{seg_id}_base.png"
                reassure = cards_dir / f"{seg_id}_reassurance.png"
                render_title_cards(base, reassure, width, height, style, seg)
                assets["base"] = base
                assets["reassurance"] = reassure
            elif kind == "end":
                end_p = cards_dir / f"{seg_id}.png"
                render_end_card(end_p, width, height, style, seg)
                assets["base"] = end_p
        else:
            if "callout" in seg and seg["callout"]:
                callout_p = cards_dir / f"{seg_id}_callout.png"
                render_callout_png(
                    callout_p,
                    width,
                    height,
                    style,
                    seg["callout"]["title"],
                    seg["callout"]["subtitle"],
                )
                assets["callout"] = callout_p
            if seg.get("end_title"):
                end_title_p = cards_dir / f"{seg_id}_end_title.png"
                render_end_title_png(
                    end_title_p,
                    width,
                    height,
                    style,
                    seg["end_title"]["title"],
                    seg["end_title"].get("subtitle", ""),
                )
                assets["end_title"] = end_title_p
            if "badge" in seg and seg["badge"]:
                badge_p = cards_dir / f"{seg_id}_badge.png"
                render_badge_png(
                    badge_p,
                    width,
                    height,
                    style,
                    seg["badge"]["label"],
                    seg["badge"].get("variant", "mod"),
                )
                assets["badge"] = badge_p
        generated[seg_id] = assets
    return generated


def compute_segment_duration(seg: dict[str, Any], probe: ProbeInfo | None) -> float:
    if seg["type"] == "card":
        return float(seg["duration"])
    # "hold_last_sec" freezes the segment's last frame for that long after the footage ends
    hold = max(0.0, float(seg.get("hold_last_sec", 0.0)))
    start = float(seg.get("trim_start", 0.0))
    end = seg.get("trim_end")
    if end is not None:
        return max(0.1, float(end) - start) + hold
    if probe is not None:
        return max(0.1, probe.duration - start) + hold
    return 0.0


def format_tc(sec: float) -> str:
    mins = int(sec // 60)
    rem = sec - mins * 60
    return f"{mins}:{rem:05.2f}"


def resolve_music_path(manifest: dict[str, Any]) -> Path | None:
    music_cfg = manifest.get("music") or {}
    rel = music_cfg.get("file")
    if rel:
        direct = TRAILER_DIR / rel
        if direct.is_file():
            return direct
    music_dir = TRAILER_DIR / "music"
    if music_dir.is_dir():
        for ext in ("mp3", "wav", "flac", "ogg", "m4a"):
            cand = music_dir / f"bed.{ext}"
            if cand.is_file():
                return cand
    return None


def check_workspace(manifest: dict[str, Any]) -> int:
    ffmpeg = find_executable("ffmpeg")
    ffprobe = find_executable("ffprobe")
    print(f"Manifest : {manifest['title']}")
    print(f"FFmpeg   : {ffmpeg or 'NOT FOUND (install: winget install Gyan.FFmpeg)'}")
    print(f"FFprobe  : {ffprobe or 'NOT FOUND'}")

    music_cfg = manifest.get("music")
    if music_cfg and music_cfg.get("file"):
        resolved_music = resolve_music_path(manifest)
        if resolved_music:
            print(f"Music    : {resolved_music.relative_to(TRAILER_DIR).as_posix()} [OK]")
        else:
            print(f"Music    : {music_cfg['file']} [OPTIONAL (missing)]")

    print("\nTimeline audit:")
    print(f"{'TC':>13}  {'Dur':>5}  {'Status':<10}  {'ID':<22}  {'Beat / Source'}")
    print("-" * 92)

    cursor = 0.0
    missing_clips = 0
    for seg in manifest["segments"]:
        seg_id = seg["id"]
        if seg["type"] == "card":
            dur = float(seg["duration"])
            status = "CARD"
            detail = seg["beat"]
        else:
            clip_path = TRAILER_DIR / seg["file"]
            probe = None
            if clip_path.is_file():
                status = "READY"
                if ffprobe:
                    probe = probe_media(ffprobe, clip_path)
                    detail = f"{seg['file']} ({probe.width}x{probe.height} @ {probe.fps}, src {probe.duration:.2f}s)"
                    trim_end = seg.get("trim_end")
                    if trim_end is not None and trim_end > probe.duration + 0.05:
                        status = "SHORT!"
                else:
                    detail = f"{seg['file']} ({clip_path.stat().st_size / (1024*1024):.1f} MB)"
            else:
                status = "MISSING"
                missing_clips += 1
                detail = seg["file"]
            dur = compute_segment_duration(seg, probe)

        tc_span = f"{format_tc(cursor)}-{format_tc(cursor + dur)}"
        print(f"{tc_span:>13}  {dur:5.1f}  {status:<10}  {seg_id:<22}  {detail}")
        cursor += dur

    print("-" * 92)
    print(f"Estimated total runtime: {format_tc(cursor)} ({cursor:.1f} s)")
    if missing_clips:
        print(f"\nMissing raw clips: {missing_clips}. Record them per packaging/nexus/TRAILER_CAPTURE.md.")
        return 1
    if not ffmpeg or not ffprobe:
        print("\nAll clips present, but FFmpeg is not installed yet (winget install Gyan.FFmpeg).")
        return 2
    print("\nReady to render! Run: python trailer/assemble_trailer.py --draft")
    return 0


def build_music_volume_expr(
    base_gain_db: float,
    duck_intervals: list[tuple[float, float, float]],
    ramp: float,
) -> str:
    """Build an FFmpeg volume expression (linear multiplier) with smooth ducking ramps."""
    base_lin = 10.0 ** (base_gain_db / 20.0)
    expr = f"{base_lin:.6f}"
    for start, end, duck_db in duck_intervals:
        if end <= start:
            continue
        duck_lin = 10.0 ** (duck_db / 20.0)
        ratio = duck_lin / base_lin if base_lin > 0 else 0.0
        r = max(0.05, min(ramp, (end - start) / 2.2))
        s1 = start + r
        e1 = end - r
        # Smooth piecewise multiplier: 1 outside [start, end], ramps to ratio inside [s1, e1]
        mult = (
            f"if(lt(t,{start:.3f}),1,"
            f"if(lt(t,{s1:.3f}),1-({1.0 - ratio:.6f})*(t-{start:.3f})/{r:.3f},"
            f"if(lt(t,{e1:.3f}),{ratio:.6f},"
            f"if(lt(t,{end:.3f}),{ratio:.6f}+({1.0 - ratio:.6f})*(t-{e1:.3f})/{r:.3f},1))))"
        )
        expr = f"({expr})*({mult})"
    return expr


def render_trailer(manifest: dict[str, Any], output_override: Path | None, draft: bool) -> int:
    ffmpeg = find_executable("ffmpeg")
    ffprobe = find_executable("ffprobe")
    if not ffmpeg or not ffprobe:
        print("Error: ffmpeg and ffprobe are required. Install with: winget install Gyan.FFmpeg", file=sys.stderr)
        return 1

    out_cfg = manifest["output"]
    width = int(out_cfg["width"])
    height = int(out_cfg["height"])
    fps = int(out_cfg["fps"])
    letterbox = int(out_cfg.get("letterbox_bars_px", 0))
    crf = 22 if draft else int(out_cfg.get("crf", 16))
    preset = "veryfast" if draft else str(out_cfg.get("preset", "slow"))
    audio_br = str(out_cfg.get("audio_bitrate", "320k"))
    out_path = output_override or (TRAILER_DIR / out_cfg["path"])
    out_path.parent.mkdir(parents=True, exist_ok=True)

    cards_dir = TRAILER_DIR / "cards"
    card_assets = generate_all_cards(manifest, cards_dir)

    # Validate every clip first and compute timeline offsets
    timings: dict[str, tuple[float, float]] = {}
    probes: dict[str, ProbeInfo] = {}
    cursor = 0.0
    for seg in manifest["segments"]:
        seg_id = seg["id"]
        if seg["type"] == "clip":
            clip_path = TRAILER_DIR / seg["file"]
            if not clip_path.is_file():
                print(f"Error: Missing raw clip {clip_path}", file=sys.stderr)
                return 1
            p = probe_media(ffprobe, clip_path)
            probes[seg_id] = p
            dur = compute_segment_duration(seg, p)
        else:
            dur = float(seg["duration"])
        timings[seg_id] = (cursor, cursor + dur)
        cursor += dur
    total_dur = cursor

    with tempfile.TemporaryDirectory(prefix="suit_trailer_") as tmp:
        tmp_dir = Path(tmp)
        part_files: list[Path] = []

        for idx, seg in enumerate(manifest["segments"]):
            seg_id = seg["id"]
            seg_start, seg_end = timings[seg_id]
            dur = seg_end - seg_start
            part_path = tmp_dir / f"{idx:02d}_{seg_id}.mkv"
            assets = card_assets.get(seg_id, {})

            cmd = [ffmpeg, "-y", "-v", "warning"]
            if seg["type"] == "card":
                base_png = assets["base"]
                cmd += ["-framerate", str(fps), "-loop", "1", "-t", f"{dur:.3f}", "-i", str(base_png)]
                cmd += ["-f", "lavfi", "-t", f"{dur:.3f}", "-i", "anullsrc=r=48000:cl=stereo"]

                filters: list[str] = [f"[0:v]fps={fps},format=yuv420p[base]"]
                v_label = "base"

                if seg.get("card_kind") == "title" and "reassurance" in assets:
                    cmd += ["-framerate", str(fps), "-loop", "1", "-t", f"{dur:.3f}", "-i", str(assets["reassurance"])]
                    delay = float(seg.get("reassurance_delay", 1.5))
                    filters.append(
                        f"[2:v]format=rgba,fade=t=in:st={delay:.3f}:d=0.45:alpha=1[r_ov]"
                    )
                    filters.append(f"[{v_label}][r_ov]overlay=0:0:shortest=1[v_reassure]")
                    v_label = "v_reassure"

                vf_post: list[str] = []
                fin = float(seg.get("video_fade_in", 0.0))
                fout = float(seg.get("video_fade_out", 0.0))
                if fin > 0:
                    vf_post.append(f"fade=t=in:st=0:d={fin:.3f}")
                if fout > 0:
                    vf_post.append(f"fade=t=out:st={max(0.0, dur - fout):.3f}:d={fout:.3f}")
                vf_post.append("format=yuv420p")
                filters.append(f"[{v_label}]{','.join(vf_post)}[vout]")

                cmd += [
                    "-filter_complex",
                    ";".join(filters),
                    "-map",
                    "[vout]",
                    "-map",
                    "1:a",
                    "-c:v",
                    "libx264",
                    "-preset",
                    "ultrafast",
                    "-crf",
                    "10",
                    "-c:a",
                    "pcm_s16le",
                    "-ar",
                    "48000",
                    "-ac",
                    "2",
                    str(part_path),
                ]
            else:
                clip_path = TRAILER_DIR / seg["file"]
                probe = probes[seg_id]
                trim_start = float(seg.get("trim_start", 0.0))
                hold = max(0.0, float(seg.get("hold_last_sec", 0.0)))
                live_dur = dur - hold
                cmd += ["-ss", f"{trim_start:.3f}", "-t", f"{live_dur:.3f}", "-i", str(clip_path)]

                extra_inputs = 1
                callout_input_idx = None
                badge_input_idx = None
                end_title_input_idx = None
                if "end_title" in assets:
                    cmd += ["-framerate", str(fps), "-loop", "1", "-t", f"{dur:.3f}", "-i", str(assets["end_title"])]
                    end_title_input_idx = extra_inputs
                    extra_inputs += 1
                if "callout" in assets:
                    cmd += ["-framerate", str(fps), "-loop", "1", "-t", f"{dur:.3f}", "-i", str(assets["callout"])]
                    callout_input_idx = extra_inputs
                    extra_inputs += 1
                if "badge" in assets:
                    cmd += ["-framerate", str(fps), "-loop", "1", "-t", f"{dur:.3f}", "-i", str(assets["badge"])]
                    badge_input_idx = extra_inputs
                    extra_inputs += 1
                if not probe.has_audio:
                    cmd += ["-f", "lavfi", "-t", f"{dur:.3f}", "-i", "anullsrc=r=48000:cl=stereo"]
                    audio_src_idx = extra_inputs
                    extra_inputs += 1
                else:
                    audio_src_idx = 0

                filters = []
                base_chain = []
                # Optional per-segment source crop, e.g. to cut a 16:9 window (and the
                # HUD) out of an ultrawide capture: {"x": 420, "y": 45, "w": 2400, "h": 1350}
                crop = seg.get("crop")
                if crop:
                    base_chain.append(
                        f"crop={int(crop['w'])}:{int(crop['h'])}:{int(crop['x'])}:{int(crop['y'])}"
                    )
                base_chain += [
                    f"scale={width}:{height}:force_original_aspect_ratio=decrease:flags=lanczos",
                    f"pad={width}:{height}:(ow-iw)/2:(oh-ih)/2:color=black",
                    f"fps={fps}",
                    "setsar=1",
                ]
                if hold > 0:
                    base_chain.append(f"tpad=stop_mode=clone:stop_duration={hold:.3f}")
                if letterbox > 0:
                    base_chain.append(f"drawbox=x=0:y=0:w=iw:h={letterbox}:color=black:t=fill")
                    base_chain.append(f"drawbox=x=0:y=ih-{letterbox}:w=iw:h={letterbox}:color=black:t=fill")
                filters.append(f"[0:v]{','.join(base_chain)}[v0]")
                v_label = "v0"

                if callout_input_idx is not None:
                    c_cfg = seg["callout"]
                    c_delay = float(c_cfg.get("delay", 0.4))
                    c_dur = float(c_cfg.get("duration", max(1.0, dur - c_delay - 0.3)))
                    c_end = min(dur, c_delay + c_dur)
                    c_fade = min(0.35, max(0.15, (c_end - c_delay) / 6.0))
                    filters.append(
                        f"[{callout_input_idx}:v]format=rgba,"
                        f"fade=t=in:st={c_delay:.3f}:d={c_fade:.3f}:alpha=1,"
                        f"fade=t=out:st={max(c_delay, c_end - c_fade):.3f}:d={c_fade:.3f}:alpha=1[cov]"
                    )
                    filters.append(
                        f"[{v_label}][cov]overlay=0:0:enable='between(t,{c_delay:.3f},{c_end:.3f})'[v_co]"
                    )
                    v_label = "v_co"

                if badge_input_idx is not None:
                    filters.append(f"[{badge_input_idx}:v]format=rgba[bov]")
                    filters.append(f"[{v_label}][bov]overlay=0:0[v_bg]")
                    v_label = "v_bg"

                if end_title_input_idx is not None:
                    # Closing title: fades in over the footage and stays up to the segment's end
                    t_cfg = seg["end_title"]
                    t_delay = float(t_cfg.get("delay", 0.0))
                    t_fade = float(t_cfg.get("fade", 0.6))
                    filters.append(
                        f"[{end_title_input_idx}:v]format=rgba,"
                        f"fade=t=in:st={t_delay:.3f}:d={t_fade:.3f}:alpha=1[tov]"
                    )
                    filters.append(f"[{v_label}][tov]overlay=0:0:enable='gte(t,{t_delay:.3f})'[v_ti]")
                    v_label = "v_ti"

                vf_post = []
                fin = float(seg.get("video_fade_in", 0.0))
                fout = float(seg.get("video_fade_out", 0.0))
                if fin > 0:
                    vf_post.append(f"fade=t=in:st=0:d={fin:.3f}")
                if fout > 0:
                    vf_post.append(f"fade=t=out:st={max(0.0, dur - fout):.3f}:d={fout:.3f}")
                vf_post.append("format=yuv420p")
                filters.append(f"[{v_label}]{','.join(vf_post)}[vout]")

                # Audio chain
                af_chain = ["aresample=48000", "aformat=channel_layouts=stereo"]
                gain_db = float(seg.get("audio_gain_db", 0.0))
                if abs(gain_db) > 0.01:
                    af_chain.append(f"volume={gain_db:.2f}dB")
                afin = float(seg.get("audio_fade_in", 0.0))
                afout = float(seg.get("audio_fade_out", 0.0))
                if afin > 0:
                    af_chain.append(f"afade=t=in:st=0:d={afin:.3f}")
                if afout > 0:
                    af_chain.append(f"afade=t=out:st={max(0.0, live_dur - afout):.3f}:d={afout:.3f}")
                if hold > 0:
                    af_chain.append(f"apad=whole_dur={dur:.3f}")
                # Optional sound effects layered onto this segment's own audio, each placed
                # "at" seconds from the segment start: {"file": "sfx/x.wav", "at": 6.4, "gain_db": -4}
                sfx_list = seg.get("sfx") or []
                if sfx_list:
                    filters.append(f"[{audio_src_idx}:a]{','.join(af_chain[:2])}[abase]")
                    mix_labels = ["[abase]"]
                    for n, sfx in enumerate(sfx_list):
                        sfx_path = TRAILER_DIR / sfx["file"]
                        if not sfx_path.exists():
                            raise FileNotFoundError(f"sfx file missing for {seg_id}: {sfx_path}")
                        cmd += ["-i", str(sfx_path)]
                        delay_ms = max(0, int(round(float(sfx.get("at", 0.0)) * 1000)))
                        filters.append(
                            f"[{extra_inputs}:a]aresample=48000,aformat=channel_layouts=stereo,"
                            f"volume={float(sfx.get('gain_db', 0.0)):.2f}dB,"
                            f"adelay={delay_ms}:all=1[sfx{n}]"
                        )
                        mix_labels.append(f"[sfx{n}]")
                        extra_inputs += 1
                    filters.append(
                        f"{''.join(mix_labels)}amix=inputs={len(mix_labels)}:duration=first:normalize=0[amixed]"
                    )
                    post = af_chain[2:] or ["anull"]
                    filters.append(f"[amixed]{','.join(post)}[aout]")
                else:
                    filters.append(f"[{audio_src_idx}:a]{','.join(af_chain)}[aout]")

                cmd += [
                    "-filter_complex",
                    ";".join(filters),
                    "-map",
                    "[vout]",
                    "-map",
                    "[aout]",
                    "-t",
                    f"{dur:.3f}",
                    "-c:v",
                    "libx264",
                    "-preset",
                    "ultrafast",
                    "-crf",
                    "10",
                    "-c:a",
                    "pcm_s16le",
                    str(part_path),
                ]

            print(f"[{idx + 1:02d}/{len(manifest['segments']):02d}] Rendering {seg_id} ({dur:.2f}s)...")
            subprocess.run(cmd, check=True)
            part_files.append(part_path)

        concat_list = tmp_dir / "concat.txt"
        concat_list.write_text(
            "\n".join(f"file '{p.as_posix()}'" for p in part_files) + "\n",
            encoding="utf-8",
        )

        # Final assemble + optional music mix
        music_cfg = manifest.get("music") or {}
        music_path = resolve_music_path(manifest)
        has_music = music_path is not None

        final_cmd = [
            ffmpeg,
            "-y",
            "-v",
            "warning",
            "-f",
            "concat",
            "-safe",
            "0",
            "-i",
            str(concat_list),
        ]

        if has_music and music_path is not None:
            start_seg = music_cfg.get("start_segment")
            end_seg = music_cfg.get("end_segment")
            m_start = timings[start_seg][0] + float(music_cfg.get("start_offset", 0.0)) if start_seg in timings else 0.0
            if end_seg in timings:
                m_end = timings[end_seg][1] - float(music_cfg.get("end_offset_from_end", 0.0))
            else:
                m_end = total_dur
            m_dur = max(0.5, m_end - m_start)

            duck_intervals: list[tuple[float, float, float]] = []
            for d in music_cfg.get("duck_windows", []):
                d_seg = d.get("segment")
                if d_seg not in timings:
                    continue
                abs_s = timings[d_seg][0] + float(d.get("offset_start", 0.0))
                abs_e = timings[d_seg][0] + float(d.get("offset_end", 0.0))
                rel_s = max(0.0, abs_s - m_start)
                rel_e = min(m_dur, abs_e - m_start)
                if rel_e > rel_s:
                    duck_intervals.append((rel_s, rel_e, float(d.get("gain_db", -24.0))))

            vol_expr = build_music_volume_expr(
                float(music_cfg.get("base_gain_db", -16.0)),
                duck_intervals,
                float(music_cfg.get("ramp_sec", 0.4)),
            )
            mf_in = float(music_cfg.get("fade_in_sec", 2.0))
            mf_out = float(music_cfg.get("fade_out_sec", 0.4))
            delay_ms = max(0, int(round(m_start * 1000.0)))

            delay_filter = f",adelay={delay_ms}|{delay_ms}" if delay_ms > 0 else ""
            final_cmd += ["-stream_loop", "-1", "-i", str(music_path)]
            music_filter = (
                f"[1:a]atrim=0:{m_dur:.3f},asetpts=PTS-STARTPTS,"
                f"aresample=48000,aformat=channel_layouts=stereo,"
                f"volume='{vol_expr}':eval=frame,"
                f"afade=t=in:st=0:d={mf_in:.3f},"
                f"afade=t=out:st={max(0.0, m_dur - mf_out):.3f}:d={mf_out:.3f}"
                f"{delay_filter}[mb];"
                f"[0:a][mb]amix=inputs=2:duration=first:normalize=0,"
                f"alimiter=limit=0.95:attack=5:release=50[amix]"
            )
            final_cmd += [
                "-filter_complex",
                music_filter,
                "-map",
                "0:v",
                "-map",
                "[amix]",
            ]
        else:
            final_cmd += [
                "-filter_complex",
                "[0:a]alimiter=limit=0.95:attack=5:release=50[amix]",
                "-map",
                "0:v",
                "-map",
                "[amix]",
            ]

        final_cmd += [
            "-c:v",
            "libx264",
            "-preset",
            preset,
            "-crf",
            str(crf),
            "-pix_fmt",
            "yuv420p",
            "-c:a",
            "aac",
            "-b:a",
            audio_br,
            "-movflags",
            "+faststart",
            str(out_path),
        ]

        print(f"Encoding final master -> {out_path} ({width}x{height} @ {fps}fps, crf={crf}, preset={preset})...")
        subprocess.run(final_cmd, check=True)
        print(f"Done! Rendered {out_path} ({total_dur:.2f}s).")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Suit Protocol trailer assembler")
    parser.add_argument("--manifest", type=Path, default=DEFAULT_MANIFEST, help="Path to edit_manifest.json")
    parser.add_argument("--check", action="store_true", help="Audit raw captures, music, and FFmpeg status")
    parser.add_argument("--cards-only", action="store_true", help="Render PNG title/end cards and lower-third overlays only")
    parser.add_argument("--draft", action="store_true", help="Fast draft encode (veryfast / CRF 22)")
    parser.add_argument("--output", type=Path, default=None, help="Override output MP4 path")
    args = parser.parse_args()

    manifest = json.loads(args.manifest.read_text(encoding="utf-8"))

    if args.cards_only:
        cards_dir = TRAILER_DIR / "cards"
        generated = generate_all_cards(manifest, cards_dir)
        count = sum(len(v) for v in generated.values())
        print(f"Generated {count} PNG overlays/cards in {cards_dir}")
        return 0

    if args.check:
        return check_workspace(manifest)

    return render_trailer(manifest, args.output, args.draft)


if __name__ == "__main__":
    raise SystemExit(main())
