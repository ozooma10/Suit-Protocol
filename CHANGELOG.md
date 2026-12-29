# Changelog

## 1.3.3 - 2026-12-28

### Bug fixes

- Fixed the helmet coming off while a seamless door to unsafe air stood open, then snapping on as you walked through. It now stays on until the door shuts or you walk away.
- Walking through a seamless door into unsafe air now plays the helmet animation instead of snapping the helmet on.

## 1.3.2

### Gameplay

- You can now use **Toggle helmet** during conversations. This requires dialogue hotkey support in OSF Settings.
- Outside combat, **Toggle helmet** now holsters a drawn weapon and draws it again when the helmet animation finishes.

### Bug fixes

- Fixed missing helmet animations after loading a save when SFSE loaded Suit Protocol before OSF Animation. You can now install or update the two mods in either order, including on exFAT drives.

### Performance

- Faster startup thanks to precompiled helmet grip data. Suit Protocol no longer builds a local grip cache.
- Reduced CPU use for idle helmet physics, headlamp checks, and helmet positioning.
- The Helmet Fit Menu now reuses helmet and clip data between preview frames.
- Removed frame profiling overhead from release builds.

### Save compatibility

- Moved follower tracking to the native plugin so Suit Protocol no longer attaches a persistent follower script to your character in saves.
