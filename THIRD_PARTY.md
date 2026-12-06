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
The preserved inputs and derivation are described in `authoring/history/README.md`.

### Starfield Heller equip

The local `helmet_held_to_head_heller.af` derives from
`scenes/mq101_001_miningscene/animstart_heller.af`, F2510-2632, with a fitted carrier,
12-frame lead and arm-clearance pass. Bethesda Game Studios authored the source.

This is a locally derived game asset; this provenance does not grant
redistribution rights. See `authoring/build_motion_variations.py` for the pinned
source hash and `docs/MOTION_VARIATIONS.md` for the derivation.

### Starfield MQ101 helmet equip sounds

The equip scenes reference Bethesda Game Studios' native Wwise events
`QSTMQ10106HellerPutOnHelmetOneshot` and `QSTMQ10108LinPutOnHelmetOneshot`.
The following unchanged extractions are kept only in the git-ignored
`authoring/local/sound-candidates/` for auditioning and timing measurements;
they are not deployed or packaged. The equip cues play from the game's sound bank:

| Local file | Original recording | Original resource | SHA-256 |
|---|---|---|---|
| `authoring/local/sound-candidates/helmet_equip_heller.wem` | `QST_MQ101_Heller_Put_On_Helmet_06_Oneshot.wav` | `sound/soundbanks/150009100.wem` | `2eeaa2778bf35ec36ad884f62541f25f8f9f42d790c02ecc894cfcfe2390f0c2` |
| `authoring/local/sound-candidates/helmet_equip_lin.wem` | `QST_MQ101_Lin_Put_On_Helmet_08_Oneshot.wav` | `sound/soundbanks/798178082.wem` | `e892594954de13f66339dc4668d18ed08bf530d7fa43b250b8eeb5dcbcbf4dc6` |

The scene generator aligns the measured contact peaks to the cropped clips,
starting Lin at F15 and Heller at F38. This records provenance for local use; it does
not grant redistribution rights to Bethesda assets.

### Assembled Starfield helmet removal foley

`Sound/OSF/SuitProtocol/helmet_unequip_foley.wav` combines short, forward-playing
snippets from Bethesda Game Studios' `ITMHelmetPickup02` (WEM `527290786`),
`ITMHelmetPickup04` (WEM `499498450`), and the Lin/Heller equip recordings above.
`authoring/build_removal_foley.py` filters and fades the edits, lowers their levels,
and aligns them to the accepted removal motion. The local audition manifest and
`build/helmet-removal-foley-20261023/timeline.json` record original source hashes,
sample cuts, gain targets, and exact frame placement. This records local provenance
and does not grant redistribution rights. The reversed Lin and whole Heller pickup
experiments are no longer referenced by the scenes or packaging allowlist; the
reversed Lin output lives only in `authoring/local/sound-candidates/`.

### Starfield hip handling foley

`Sound/OSF/SuitProtocol/helmet_unstow_foley.wav` and `helmet_stow_foley.wav`
use short forward-playing excerpts from Bethesda Game Studios' `ITMHelmetPickup04`,
`ITMHelmetPickup02`, and `ITMHelmetPutdown02`. The authoring manifest under
`build/vanilla-helmet-audio-20261023` identifies original resource IDs and hashes;
`authoring/build_handling_foley.py` records sample cuts, filters, gain and frame
placement in its output receipt. These are private local derivatives; this
provenance does not grant redistribution rights to game assets.

`Sound/OSF/SuitProtocol/helmet_unequip_foley_1p.wav` is the removal foley from
frame 42 followed by the stow foley, with no other edit
(`authoring/build_first_person_foley.py`). The same provenance applies.

### Former custom helmet unseal and seal candidates

The former unseal and generic seal candidates are edited, filtered, and layered derivatives
of these Creative Commons CC0 1.0 recordings from Freesound:

- **Click of a Motorcycle Helmet Visor** by **rylandbrooks**
  https://freesound.org/people/rylandbrooks/sounds/328103/
- **Steam/hiss** by **wubitog**
  https://freesound.org/people/wubitog/sounds/234782/

Local derivatives in the git-ignored `authoring/local/sound-candidates/`
(neither is used by the scenes, deployed, or packaged):

- `seal.wav`
- `unseal.wav`

## Code

### CommonLibSF

- Project: https://github.com/ozooma10/commonlibsf
- The local 0.2.0 release build uses CommonLibSF revision
  `9a1b65829e5c4c6278257fd27b1af8fcb1e29d63` with its
  `lib/commonlib-shared` submodule at `9fbb74d628134ab4ea3a3cf5c0ed3f7eeabbd01d`.
- License: GPL-3.0-or-later with the project's modding/linking exceptions
- Suit Protocol links against CommonLibSF; the library remains under its own
  license and corresponding-source requirements.

### OSF Animation (Scene, Engine Services and Persistence API headers)

- Project: https://github.com/ozooma10/osf-animation
- License: GPL-3.0-or-later with the project's modding/linking exception
- The Scene API 3.0 header comes from commit `c52feac`. The Engine Services API 6.0
  header and its actor-state and preparation types come from commit `ee141dd0`.
- The Persistence API 1.0 header comes from commit `cd43b16`.
- Suit Protocol discovers these interfaces at runtime. The full commit IDs,
  source paths and header hashes are recorded in `sdk-lock.json`.

### OSF Settings (native SDK headers)

- Author: ozooma10 / OSF Settings project
- License: GPL-3.0-or-later with the project's modding/linking exception
- Files: `src/Integration/OSFSettings.h` and `OSFSettingsRegistry.h`, from v1.1.2.
  Header-only ABI 1.0 consumers; Settings is discovered at runtime.
- Exact provenance and hashes: `sdk-lock.json`.
