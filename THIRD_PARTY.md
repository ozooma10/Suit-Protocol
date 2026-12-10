# Third-Party Notices

## Assets

### Starfield MQ101 Lin helmet motion

`helmet_held_to_head.af` is derived from Starfield's `scenes/mq101_001_miningscene/female/animstart_lin.af` 

The first-person clips (`helmet_1p_equip.af`, `helmet_1p_remove.af`) retarget the Lin equip, removal, and hip motions onto Starfield's first-person arm hierarchy.

### Starfield Heller equip

`helmet_held_to_head_heller.af` derives from `scenes/mq101_001_miningscene/animstart_heller.af` (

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
