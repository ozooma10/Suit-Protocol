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
| Settings | One General group with helmet control, companion animation, hip display, and two optional hotkeys. Animation, departure preparation, exposure handling, and timing are built in. Current formats only; no development migration or compatibility aliases. |
| First-person action | Committed contacts plus a 0.35 s equip / 0.28 s removal colour pulse and release tail. No recurring air, overlay or camera movement. Owned native modifier instance with pointer-specific cleanup; no ESM. Scoped live checks pass; perceptual acceptance remains open. |

## Simplified settings validation (2026-10-22)

The five-control revision builds in releasedbg with test hooks disabled. All
160 C++ tests pass, including menu grouping/defaults and rejection of the removed
settings, profile placement, fitted-model gating, and save ownership. The schema
validates against OSF Settings' published JSON schema. The visibility fixture
now uses explicit instant script requests instead of the removed animation
setting; its PowerShell syntax check passes, but it has not been rerun in-game.

Deployed locally on 2026-10-22 with Starfield closed and the shared runner lock
held. All 22 copied files match their source SHA-256 hashes; seven existing files,
including the tuned profile and unrelated preview assets, were preserved.
Overwritten files were backed up. The deployment uses the exact verified
`build/local-20261020` candidate after preflight detected that XMake's shared
active output directory had changed to `build/revival`.
[Deployment receipt](../build/local-deployment/20261022-simple-settings/receipt.json).
Fresh in-game checks verified the five-control menu, mode/companion/hip changes,
both hotkeys, automatic follower lifecycle and save/load, the exposure guard,
five-second instant fallback, and animated recovery after holstering. Earlier
test setup/assertion failures remain recorded; component continuations passed,
but the corrected combined runner was not rerun end to end. A fresh real-door
departure check was not performed before the user's wrap-up request. See the
[settings audit](SETTINGS_AUDIT.md#in-game-checks-2026-10-22) for exact evidence
and limits. The game was closed normally, temporary MO2 state was cleaned up,
and original keybindings and the Default profile were restored.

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

Two gates stand between the current build and a public release, and neither is
met. Gate rationale and ordering are in [DESIGN.md](DESIGN.md#roadmap).

1. **First-person layer — implemented, acceptance open.** The rejected spaced-air
   prototype has been replaced by transient equip/unequip pulses. Committed
   seal/release contacts cover animated and instant changes; first-person removal
   adds the release tail. A faint colour pulse decays over 0.35 s / 0.28 s and
   removes only its retained native instance. No overlay, recurring sound,
   world muffle, camera or FOV effect is present. Production build, 170 C++ tests
   and harness tests pass. A fresh private game session verified first-person
   animated and instant/fallback pulses, third-person suppression, silent
   reconciliation/idle, colour restoration and same-form effect isolation.
   The first normal-install test was imperceptible to the user despite completed
   pulses. The revised candidate increases strength and holds the peak for 60 ms.
   Actual aiming/combat/menu interruption and the user's perceptual acceptance
   remain unqualified. See [first-person evidence](FIRST_PERSON_VALIDATION.md).
2. **Fresh in-game visual acceptance — outstanding.** Rear-view clearance for
   the raised helmet paths, the current hip placement candidate, and all-angle
   hair clearance during the transition are unverified in game. Natural
   walking/controller feel and continuous motion through arrival and departure
   are also unrecorded.

Everything in the implemented-behavior table above is built and locally
validated to the extent its topic document records. Capture for launch material
is downstream of gate 2: shooting it exercises uninterrupted full-length motion
from several angles, which is the harshest available acceptance test, so expect
the shoot itself to surface fit problems.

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
