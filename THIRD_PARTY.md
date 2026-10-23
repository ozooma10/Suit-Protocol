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

The current local `helmet_held_to_head.af` test candidate is derived from the
installed game's `scenes/mq101_001_miningscene/female/animstart_lin.af`, source
frames 2958-3110. Bethesda Game Studios is the source of the motion. Local edits
normalize placement, fit/rebase the helmet carrier, and add a 12-frame lead-in.
The original Read the Room-derived equip candidate is retained in the local
pre-integration backup. This entry records provenance for the local deployment;
it does not grant redistribution rights to Bethesda assets.

The local `helmet_head_to_held.af` candidate uses the accepted fitted Lin crop
in reverse, with the chin adjustment shortened, a 12-frame entry pose, and an
18-frame blend into the prior Read the Room-derived held endpoint. Its 141-frame
motion was accepted as a private preview before promotion to normal removal.
The preserved inputs and derivation are described in `authoring/README.md`.

### Starfield Heller equip and bareheaded carry gestures

The local `helmet_held_to_head_heller.af` derives from
`scenes/mq101_001_miningscene/animstart_heller.af`, F2510-2632, with a fitted carrier,
12-frame lead and arm-clearance pass. Bethesda Game Studios authored the source.

`helmet_side_hold.af` and `helmet_side_gesture.af` use arm/body motion from
`melee/unarmed/relaxed_standingthinking_nohelmet01.af`. The lower carry rolls the
forearm/occupied hand together and retains the existing Read the Room-derived
finger and carrier grip. `helmet_held_to_side.af` and `helmet_side_to_held.af`
bridge that pose to the existing held endpoint. The left-hand gesture shortens
the sustained thought and later idle while retaining the reach/lowering.
These are locally derived game assets; this provenance does not grant
redistribution rights. See `authoring/build_motion_variations.py` for pinned
source hashes and `docs/MOTION_VARIATIONS.md` for the derivation.

### Helmet seal and unseal sounds

Suit Protocol's helmet sound cues are edited, filtered, and layered derivatives
of these Creative Commons CC0 1.0 recordings from Freesound:

- **Click of a Motorcycle Helmet Visor** by **rylandbrooks**
  https://freesound.org/people/rylandbrooks/sounds/328103/
- **Steam/hiss** by **wubitog**
  https://freesound.org/people/wubitog/sounds/234782/

Distributed derivatives:

- `Sound/OSF/SuitProtocol/seal.wav`
- `Sound/OSF/SuitProtocol/unseal.wav`

## Code

### CommonLibSF

- Project: https://github.com/ozooma10/commonlibsf
- Build revision: `e1096784d5cb3263953f6e2ceeed1f12c2a14ebc`
- License: GPL-3.0-or-later with the project's modding/linking exceptions
- Suit Protocol links against CommonLibSF; the library remains under its own
  license and corresponding-source requirements.

### OSF Animation (Scene and Engine API headers)

- Project: https://github.com/ozooma10/osf-animation
- License: GPL-3.0-or-later with the project's modding/linking exception
- Files: `src/Integration/OSFSceneAPI.h` (ABI 1.3) and `OSFEngineAPI.h` (ABI 3.0),
  from 1.5.0 preparation commit b374bfc. Runtime discovery; no library linked.
- Exact provenance and hashes: `sdk-lock.json`.

### OSF Settings (native SDK headers)

- Author: ozooma10 / OSF Settings project
- License: GPL-3.0-or-later with the project's modding/linking exception
- Files: `src/Integration/OSFSettings.h` and `OSFSettingsRegistry.h`, from v1.1.2.
  Header-only ABI 1.0 consumers; Settings is discovered at runtime.
- Exact provenance and hashes: `sdk-lock.json`.
