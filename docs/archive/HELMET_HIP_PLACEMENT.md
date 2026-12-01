# Tucked hip placement and continuous release

The 2026-10-22 candidate hangs the helmet against the rear-right hip, with the
visor angled out/down and a small intentional overlap into the suit. It replaces
the old rearward resting pose with the same placement used by release and pickup:

- `C_Hips` position: `[0.180, 0.085, -0.075]` metres in the attachment frame.
- Authored XYZ rotation: `[16.745165, -150.558502, -58.589766]` degrees.
- Scale: 1. These are the built-in `stowAttachment` values; release and pickup
  use the same placement, so profiles no longer carry a separate handoff pose.

The old profile moved about 15.5 cm between two different poses after release.
The new animations deliver/retrieve the shell at the resting pose. Only the
right biceps, forearm and wrist rotation tracks change. The original hand grip,
carrier, fingers, body, arm lengths, other channels, 25-frame durations and scene
cue times are retained. The approaching pickup hand uses the F15 grip while the
carrier is invisible; its earlier hidden repositioning is not a hand target.

At the stow cue the native runtime captures the owned scene prop in the hip
parent's space, retaining its model correction exactly once. The persistent clone
starts at that same transform. After the 34 ms overlap, it smoothly interpolates
to the fitted resting pose over 250 ms with quaternion rotation interpolation.
This absorbs the remaining live torso/idle difference from the neutral reference
without an instantaneous transform change. An unavailable scene prop uses the
authored handoff placement. Existing world reset, rebind, interruption and custom
profile handling remain in force.

## Authoring and verification

`python authoring/fit_helmet_hip.py` reads hash-checked original clips from commit
`2c23b29` and writes candidates plus `fit-report.json` under
`build/helmet-hip-placement`. It uses the local human rig and CALUMI tools;
those extracted inputs are not distributed. After checking the report, copy
both candidate AFs to dist and keep the two shipped profile placements aligned
with the script's `POSITION` and `ROTATION` constants.

The reference applies the runtime right-arm mask over the neutral human body.
Every encoded key is checked; cue placement errors are below 0.07 mm and 0.011
degrees. Maximum arm reach is 92.95% on release and 98.95% on pickup. Other packed
tracks and non-rotation channels are verified unchanged. Both AFs pass the
native importer; the native plugin build, core suite and five model-fit tests
pass. These checks do not establish rendered contact or between-key motion.

The first in-game user check found the placement close, but reported a brief
jump toward the head during stow. The new native handoff had treated the engine's
transposed rotation storage as ordinary column-vector matrices when converting
the scene prop from world to hip space. That can mirror the below-hip offset
upward and also gives the wrong order for rotation composition. The correction
converts both inputs to the same authored convention used for placement, then
converts the relative result back once. A numeric regression covers a rotated,
translated, scaled hip and a noncommuting helmet rotation; invalid captures
retain the authored fallback. The profile and AFs are unchanged by this fix.

Fresh in-game acceptance of the corrected transfer is pending: inspect both
directions from rear and side, especially the release overlap, pickup approach,
torso motion and different body/suit shapes. No game was launched by the agent.

Normal deployment preserves installed `profiles.json`. This change also needs
the new default block deployed deliberately, with a backup and preservation of
any explicit per-helmet overrides; otherwise the new clips meet the old position.

The local MO2 deployment on 2026-10-22 replaced the DLL/PDB, both AFs and the
inspected unchanged default profile. All five copies were hash-verified; the
other 24 installed files were unchanged. The game was closed and the shared
runner lease was held. Backups and exact hashes are in
`build/helmet-hip-placement/deployment-20261022-021613/deployment.json`.

The handoff coordinate correction passed the production plugin build and core
suite, including the rotated-hip regression. Its DLL/PDB were deployed with the
game closed and the shared lease held; both copies were hash-verified and all
27 other installed files (including profiles and AFs) were unchanged. Backup and
hashes: `build/helmet-hip-placement/handoff-correction-20261022-022904/deployment.json`.
The corrected DLL SHA-256 is
`BF03CB27A8D8399059FE170D12D08F9404B90C8B1CD7976304C7C25EA1465785`.
