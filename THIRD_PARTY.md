# Third-Party Notices

## Assets

### Read the Room

Suit Protocol's pickup, stow, and hold animations, plus the held endpoint used
in the Lin removal blend, are converted and modified from **Read the Room** by
**istayzoomin**:

https://www.nexusmods.com/skyrimspecialedition/mods/77605

The original author permits asset reuse, modification, and conversion to other
games with credit. These assets remain noncommercial. Donation Points are
permitted under the author's stated permissions.

Converted files:

- The final held-pose blend in `helmet_head_to_held.af`
- `helmet_held_to_stow.af`
- `helmet_stow_to_held.af`
- `helmet_hold.af`

### Starfield MQ101 Lin helmet motion

`helmet_held_to_head.af` is derived from Starfield's
`scenes/mq101_001_miningscene/female/animstart_lin.af` (source frames 2958-3110),
authored by Bethesda Game Studios. Edits normalize placement, fit/rebase the
helmet carrier, and add a 12-frame lead-in.

`helmet_head_to_held.af` uses the fitted Lin crop in reverse, with the chin
adjustment shortened, a 12-frame entry pose, and an 18-frame blend into the
Read the Room-derived held endpoint. The first-person clips
(`helmet_1p_equip.af`, `helmet_1p_remove.af`) retarget the Lin equip, removal,
and hip motions onto Starfield's first-person arm hierarchy. The preserved
inputs and derivation are described in `authoring/history/README.md` and
`test/game/first-person/README.md`.

### Starfield Heller equip

`helmet_held_to_head_heller.af` derives from
`scenes/mq101_001_miningscene/animstart_heller.af` (F2510-2632), authored by
Bethesda Game Studios, with a fitted carrier, 12-frame lead, and arm-clearance
pass. See `authoring/build_motion_variations.py` for the pinned source hash and
`docs/MOTION_VARIATIONS.md` for the derivation.

### Starfield MQ101 helmet equip sounds

The third-person equip scenes and first-person equip idle reference Bethesda
Game Studios' native Wwise events `QSTMQ10106HellerPutOnHelmetOneshot` and
`QSTMQ10108LinPutOnHelmetOneshot`, played directly from the game's sound bank.
No unchanged game audio files are packaged. The scene generator aligns the
measured contact peaks to the cropped clips, starting Lin at F15 and Heller at
F38 (and starting Lin's event on the opening frame of the first-person equip
idle).

### Starfield helmet removal and hip handling foley

- `Sound/OSF/SuitProtocol/helmet_unequip_foley.wav` combines short,
  forward-playing snippets from Bethesda Game Studios' `ITMHelmetPickup02`
  (WEM `527290786`), `ITMHelmetPickup04` (WEM `499498450`), and the Lin/Heller
  equip recordings above, filtered, faded, lowered in level, and aligned to the
  removal motion (`authoring/build_removal_foley.py`).
- `Sound/OSF/SuitProtocol/helmet_unstow_foley.wav` and
  `Sound/OSF/SuitProtocol/helmet_stow_foley.wav` use short forward-playing
  excerpts from Bethesda Game Studios' `ITMHelmetPickup04`, `ITMHelmetPickup02`,
  and `ITMHelmetPutdown02` (`authoring/build_handling_foley.py`).
- `Sound/OSF/SuitProtocol/helmet_unequip_foley_1p.wav` trims the removal foley
  from frame 42 and appends the stow foley for the first-person removal idle
  (`authoring/build_first_person_foley.py`).

All Starfield-derived animations and foley originate from Bethesda Game Studios
game assets and are provided solely for use with Starfield.

## Code

### CommonLibSF

- Project: https://github.com/ozooma10/commonlibsf
- The 0.2.0 release build uses CommonLibSF revision
  `cde0d152083cf79e986de5777935d193d4701ed2` with its
  `lib/commonlib-shared` submodule at `9fbb74d628134ab4ea3a3cf5c0ed3f7eeabbd01d`.
- License: GPL-3.0-or-later with the project's modding/linking exceptions
- Suit Protocol links against CommonLibSF; the library remains under its own
  license and corresponding-source requirements.

### OSF Animation (Scene, Engine Services, Persistence, and Clip Pose APIs)

- Project: https://github.com/ozooma10/osf-animation
- License: GPL-3.0-or-later with the project's modding/linking exception
- The Scene API 2.0 header comes from commit `96e5013`. The Engine Services API
  1.0 header comes from commit `4b2e375`, with actor-state and preparation types
  from commit `ee141dd0`. The Persistence API 1.0 header comes from commit
  `cd43b16`.
- Per-mesh hand grips also discover the optional `OSF_RegisterClipPoseV1` export
  at runtime (declared locally in `src/Integration/OSFClipPose.h`).
- Exact commit IDs, source paths, and LF header hashes are recorded in
  `sdk-lock.json`.

### OSF Settings (native SDK headers)

- Author: ozooma10 / OSF Settings project
- License: GPL-3.0-or-later with the project's modding/linking exception
- Files: `src/Integration/OSFSettings.h` (commit `f92cabd`) and
  `src/Integration/OSFSettingsRegistry.h` (`v1.1.2`).
  Header-only ABI 1.0 consumers; OSF Settings 1.2.0+ is discovered at runtime.
- Exact provenance and hashes: `sdk-lock.json`.
