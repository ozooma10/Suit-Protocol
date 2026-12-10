# Local Trailer Workspace (`trailer/`)

The lightweight scripts and manifest (`README.md`, `edit_manifest.json`,
`assemble_trailer.py`, `setup_shoot.py`) are tracked in Git so you can move
between machines cleanly. Large media and generated outputs (`raw/`, `music/`,
`cards/`, `bat/`, `renders/`) remain gitignored.

## Layout

- `raw/` — Drop your 60 fps OBS/ShadowPlay recordings here using the filenames
  listed in `packaging/nexus/TRAILER_CAPTURE.md` (and `edit_manifest.json`).
- `music/` — Optional royalty-free ambient sci-fi music bed (`bed.mp3` or `bed.wav`).
- `cards/` — Auto-generated 1920x1080 PNG title cards, lower-third callouts,
  and Vanilla/Suit Protocol A/B badges.
- `renders/` — Output MP4 renders (`suit_protocol_trailer.mp4`).
- `edit_manifest.json` — Declarative timeline (clip trims, audio levels,
  segment-anchored music ducking, callout copy, and card timings).
- `assemble_trailer.py` — Audits takes, generates PNG overlays, and renders
  the trailer via FFmpeg.

## Quick Commands

```powershell
# 1. Check raw clips, music, and FFmpeg status
python trailer/assemble_trailer.py --check

# 2. Preview/regenerate title cards and lower-third PNGs (no FFmpeg required)
python trailer/assemble_trailer.py --cards-only

# 3. Install FFmpeg once (if not yet installed), then open a new shell
winget install Gyan.FFmpeg

# 4. Fast draft render while tuning trim timestamps in edit_manifest.json
python trailer/assemble_trailer.py --draft

# 5. Final high-quality YouTube/Nexus master render
python trailer/assemble_trailer.py
```
