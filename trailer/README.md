# Trailer

Recordings, music and renders stay local. Only the scripts and `edit_manifest.json` are in Git.

1. Install the console shortcuts. Each `bat sp_*` command sets up one shot. `--list` shows them all and
   `--remove` uninstalls them.

   ```powershell
   python trailer/setup_shoot.py
   ```

2. Record into `trailer/raw/` using the filenames in `edit_manifest.json`.
3. Check the clips, then render. Add `--draft` for a quick preview. Needs FFmpeg.

   ```powershell
   python trailer/assemble_trailer.py --check
   ```

   ```powershell
   python trailer/assemble_trailer.py
   ```

## Recording

- 60 fps, game music at 0, effects at 100. Motion blur, depth of field and frame generation off.
- Run `bat sp_prep` first. Hide the HUD with `tm`. Use `tfc` for free camera, not `tfc 1`, which pauses the game.
- Holster your weapon, walk, and leave two seconds before and after each motion.
- Don't cut inside an animation. If it clips or falls back to the instant swap, reshoot it.
- Only use sounds and effects that are in the mod.
- For the vanilla comparison, use the same save, camera and FOV with the mod disabled.
