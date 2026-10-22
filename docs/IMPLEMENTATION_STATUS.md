# Implementation status

Updated 2026-10-22. Suit Protocol 0.2.0 is local development work. This page is
current state; dated run evidence belongs in the linked topic documents.

## Implemented behavior

| Area | Current contract |
|---|---|
| Helmet presentation | Real helmet stays equipped; five scenes move its visual between head, hand and hip. Cue-gated commit, countermand, interruption and world-reset cleanup. |
| Automatic mode | Vanilla preference and each actor's environment determine the target. Motion waits for a clean window; permanent fitting gaps or a bounded timeout use the instant swap. |
| Commitment | A cue-confirmed animated state gets a built-in 2 s settle. Manual/critical requests bypass it. Loading, stagger and commitment pause the deferral clock. |
| Fitting and appearance | 19 measured ground/worn pairs, covering 49 surveyed armor forms. Native sex-aware selection; identity-based fit on every attach cue, material application once per clone. Unmeasured female models and approximate fits remain unsupported. |
| Companion | One active human follower, independent runtime/protocol and ownership. Waiting/dismissal/replacement, unloaded cleanup, saved restoration and bounded roster recovery. Matching safe-air motions stagger by 2 s. |
| Dialogue | An already-held committed pose pauses through dialogue and resumes at its original speed. Dialogue does not start new motion. |
| Departure | Sustained approach plus confirmed destination and clearance; no camera targeting. Cancellation withdraws queued work while started motion completes. |
| Airlocks and ships | Occupied outward airlock cycles hold sealing until confirmed return. Cockpit Exit Ship seals instantly for confirmed exposed travel; Get Up and breathable/docked travel do not. Following-companion arrival recovery is bounded. |
| Settings | Six General controls (including two hotkeys), three Advanced controls, Animated/Instant choices, and built-in timing. Current formats only; no development migration or compatibility aliases. |

## Simplified settings validation (2026-10-22)

Production DLL build passed with test hooks disabled. All 160 C++ tests passed,
including current setting parsing, menu grouping/defaults, profile placement,
fitted-model gating, and save ownership. The updated Papyrus declaration
compiled. The schema passed validation against OSF Settings' published JSON
schema; offline PowerShell harness and syntax checks passed. No deployment or
fresh in-game menu check was performed for this change.

The mod is unreleased. Settings migration, retired-key handling, old animation
aliases, old profile parsing, obsolete companion save readers, compatibility-only
Papyrus natives, and deployment migration lists have been removed. See the
[settings audit](SETTINGS_AUDIT.md) for scope and current formats.

## Cleanup and validation

The 2026-10-22 cleanup removes 95 copied scene variants and scene-ID settings.
Only the five built-in scenes ship. Animation styles are Full, Instant, and Adaptive.
Tuned `profiles.json` is preserved; the sample now demonstrates inherited overrides.

Polling tokens, lazy automatic deferral selection, combat-edge handling,
Papyrus dispatch and guarded native verification are shared. Airlock activation
candidates retain their independent deadlines and shared token sequence.
All 20 game scenarios use one harness with explicit Companion/Arrival fixture
selection and guaranteed lease disposal.

- Production DLL build: passed, `suit_test_hooks=false`.
- C++ core suite: 162 groups passed, including poll reset/deadline behavior,
  deferral precedence/lazy reads, and all base-scene attach/fit-cue contracts.
- Python: five checks passed; generated native table is current and float32
  corrections recover the measured transforms within the test tolerance.
- PowerShell: scenario, fixture and packaging syntax passed; offline harness
  lifecycle checks passed for success, scenario failure, cleanup failure,
  report failure and setup failure.
- Fresh in-game validation: seven companion lifecycle groups and four measured
  helmets on both player and Sarah passed native fitting checks, with inspected
  samples of removal, reseat, countermand, stow and repeated holds. All five base
  routes were exercised. The additional automatic follower run was stopped at
  user request; its partial results are not a completed scenario pass. Exact
  payloads, retained failures and visual limits: [cleanup validation](CLEANUP_VALIDATION.md).

## Evidence and next gate

Start with [cleanup validation](CLEANUP_VALIDATION.md) for the completed runtime
fitting, reattachment, player/companion isolation, interruption and save/load checks,
and [acceptance](ACCEPTANCE.md) for the remaining gates.
Natural walking/controller feel, continuous motion/audio, broader equipment,
ship/station layouts and natural long loads remain separate checks.

| Topic | Source contract and recorded evidence |
|---|---|
| Companion | [Implementation](COMPANION_IMPLEMENTATION.md), [native apparel](COMPANION_APPAREL.md), [accepted and rejected runs](COMPANION_VALIDATION.md) |
| Helmet geometry | [Model alignment](HELMET_MODEL_ALIGNMENT.md), [survey](HELMET_FIT_SURVEY.md), [appearance](HELMET_APPEARANCE.md), [female validation](FEMALE_HELMET_VALIDATION.md) |
| Departure | [Sealing](DEPARTURE_SEALING.md), [wall/pass-by evidence](DEPARTURE_VALIDATION.md), [commitment](COMMITMENT.md) |
| Travel and motion | [Airlocks](AIRLOCK_CYCLES.md), [ship exits and recovery](SHIP_EXIT_CHECKS.md), [sampled production motion](MOTION_VALIDATION.md) |
| Tooling | [Game scenarios](../test/game/README.md), [authoring](../authoring/README.md), [packaging](../packaging/README.md) |

Older test counts, hashes and installed-profile state describe their named
runs, not the current installation. The prior implementation diary, August
handoff and superseded plans are recoverable in Git at revision `7aa1489`.
Local deployment backups and receipts remain under `build/local-deployment/`.
