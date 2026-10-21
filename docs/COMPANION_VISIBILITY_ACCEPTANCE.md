# Companion visibility retest — 2026-10-20

Historical indoor-visibility result below. The later
[native handoff fix and retest](COMPANION_HELMET_HANDOFF.md) resolves the overlap
and records the currently deployed candidate.

The indoor worn-helmet endpoint is fixed. **Seven state/lifecycle scenario groups
pass; full motion visual acceptance remains open.** The removal capture shows a
brief overlap of the worn helmet and the lifted prop. Do not count successful
endpoints or actor-value readback as proof that the handoff is visually correct.

## Change and validation

Native change: `463aef0`. The explicitly bound companion holds vanilla
`ActorShouldShowSpacesuitCosmetic_AV` (`A73F8`) at 1, so its equipped suit and
pack are visible along with the helmet. The suit stays visible through removal
and stow; release restores the original outfit. The player does not acquire this
override. `COMP` v2 saves its ownership separately; v1 remains readable.

Installed Starfield.esm conditions `E55E4` and `BEA53` establish the show-suit
preference and equipped-suit prerequisite. A private A/B probe showed Sarah's
worn Constellation suit/helmet at `A73F8=1` and her civilian outfit again at 0.
Probe evidence: `build/companion-acceptance/artifacts/20261021-001759-242-SuitCompanion/`,
especially `suit-gate-on-stationary.png` and `suit-gate-restored.png`. AI was
briefly held for framing in that probe, then restored; the regression run below
did not disable AI.

MSVC releasedbg native build and the core regression suite passed. The core
tests include original suit values 0/1, ownership across save/restoration, an
external write, and separation from the player's six-bit snapshot. Deployment
ran with Starfield stopped, preserved the installed profiles.json, and verified
the copies. Built and installed DLL SHA-256:
`B1F8CFB46A3B1730B9123C8213CF5DBE3FC797658E49E7012453A04655C497B0`.

## Fresh private run

Artifacts: `build/companion-acceptance/artifacts/20261021-002920-356-SuitCompanion/`.
Artifact timestamps are UTC; the local test date is October 20.

- Starfield 1.16.244.0; process 27344, creation time `134370161638381492`;
  native session `3E9E99BB-2127-457A-9733-EB31A6DA77D1`.
- Sarah reference `00005986`, NPC Constellation helmet `00104632`.
- Fresh disposable copy of the prepared Save6 and its sidecar. Original source
  hashes were checked unchanged after the tests.
- Runner: `test/game/Run-Companion.ps1`, copied into the artifact directory.
  `companion-regression.json` and the per-case logs retain the observations.

| Scenario group | Result |
| --- | --- |
| Exposed refusal | Removal rejected on Chawla; no scene started. |
| Sarah indoor cycle | Sealed -> removal -> stowed -> sealed, player unchanged. Native suit stayed visible. Both sealed endpoint captures show the worn helmet; stow shows bare head and hip prop. |
| Overlapping scenes | Player and Sarah removal overlapped and settled independently with two hip props. |
| Independent release | Sarah released during replacement; the player's replacement continued to completion. Her civilian outfit returned. |
| Save/load during motion | Both moving before save. Load recovered player ownership `0x3` and companion `0x140`, with idle scenes and a visibly worn Sarah helmet. Subsequent release restored her civilian outfit, proving the original suit value survived the load. |
| Equipment interruption | Unequipping Sarah's helmet interrupted/released her session. The original helmet was re-equipped and verified through a fresh bind; release completed. |
| Native/external hiding | An external `A73F8=0` write and a separate `B120E=1` force-hide each released the session. Force-hide was restored to 0, and a final bind/release succeeded. |

Inspected captures include `indoor-bound-helmet.png`, `sarah-stowed.png`,
`sarah-sealed.png`, `overlapping-stowed.png`, `motion-load-helmet-restored.png`,
`motion-load-release-outfit.png` and `final-native-outfit.png`.

## Remaining visual issue and limits

`sarah-removal-motion.png` shows the held prop lifted above Sarah while the worn
shell is still visible. Scene-prop appearance is logged at 20:30:22.870 local;
the capture completes at 20:30:23.469, and the next dump reports UNSEALED at
20:30:23.681. These timestamps do not establish the exact
duration or rendered-frame ordering. The subsequent stowed capture has no worn
helmet. Native NPC apparel refresh latency is a hypothesis, not a traced cause.
Follow-up framing captures obscured or missed Sarah and do not resolve this gap.

The next visual investigation is the native-worn to held-prop handoff. Exact hand
contact, fade timing, all equipment/locations, unloaded release, dismissal/death
and spatial audio are not accepted by this run. Automatic follower enrollment
and arrival/departure behavior remain unimplemented.

The first rerun (`20261021-002438-381-SuitCompanion`) stopped in test infrastructure:
PowerShell recursively serialized FileInfo after creating the motion save. Its
completed checks and failure report are retained. The runner now logs scalar
file metadata; the fresh run above completed all seven groups.

Final live state: original Sarah helmet equipped, companion binding cleared,
native outfit restored. The private game remains open for inspection; registered
temporary-profile cleanup is deferred until it exits normally.
