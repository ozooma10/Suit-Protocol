# Implementation status

Updated 2026-12-01. Suit Protocol 0.2.0 is an unreleased third-person mod.

## Release state

A 0.2.0 ZIP was staged on 2026-11-30 and verified against a clean Cydonia test
installation, and the maintainer confirmed that the game-derived motion clips
and edited foley can ship. [Asset notices](../THIRD_PARTY.md) · Hashes, receipts
and playtest results: [0.2.0 release log](archive/RELEASE_0.2.0_VALIDATION.md)

`master` has changed since that ZIP. The 2026-12-01 cleanup replaced request
reasons and priorities with four kinds (a breaking `RequestState` Papyrus
signature), removed `settings.json` and the shipped `profiles.json`, and moved
test-hook code out of production files. The November playtest used Engine Services
5.0. For `master`, recompile `SuitProtocolNative.pex`, package it with the matching
DLL, and verify a clean install with OSF Animation 2.0 providing Engine Services 1.0.

Two items remain before the first public release.

- Make the OSF Animation 2.0 build with Engine Services 1.0 available to players.
  Published OSF Settings 1.1.2 already passed the November clean installation
  test. [Animation releases](https://github.com/ozooma10/osf-animation/releases) · [Settings releases](https://github.com/ozooma10/osf-settings/releases)
- Run the final third-person presentation check with a physical controller
  using the Suit Protocol and OSF Animation archives selected for publication.
  Watch head, hair and hip clearance from close side and rear views and listen
  to the native Lin and Heller equip cues in game. The fixed build already has
  keyboard doorway, companion stow and weapon-interruption evidence.
  [Release scope](DESIGN.md#roadmap) · [Doorway results](archive/RELEASE_0.2.0_VALIDATION.md#november-30-doorway-fix)

## Implemented behavior

| Area | Current contract |
|---|---|
| Helmet presentation | The real helmet stays equipped. Five base routes and two Heller equip variants move its visual between head, hand and hip using six clips. Cue-gated commit, countermand, interruption and world-reset cleanup. |
| Automatic mode | Vanilla preference and each actor's environment determine the target. Motion waits for a clean window; permanent fitting gaps or a bounded timeout use the instant swap. |
| Commitment | A cue-confirmed animated state gets a built-in 2 s settle. Manual requests and new environment information bypass it. Loading, stagger and commitment pause the deferral clock. |
| Fitting and appearance | 19 measured ground/worn pairs, covering 49 surveyed armor forms. Native sex-aware selection; identity-based fit on every attach cue, material application once per clone. Unmeasured female models and approximate fits remain unsupported. |
| Companion | All active human followers with fitted helmets, each with independent runtime, protocol and save ownership. Waiting/dismissal/replacement, unloaded cleanup, saved restoration and bounded roster recovery. Matching safe-air motions stagger by 2 s. |
| Dialogue | An already-held committed pose pauses through dialogue and resumes at its original speed. Dialogue does not start new motion. |
| Departure | Sustained approach plus confirmed destination and clearance; no camera targeting. Cancellation withdraws queued work while started motion completes. |
| Airlocks and ships | Occupied outward airlock cycles hold sealing until confirmed return. Cockpit Exit Ship seals instantly for confirmed exposed travel; Get Up and breathable/docked travel do not. Following-companion arrival recovery is bounded. |
| Requests | Three kinds, weakest to strongest: automatic, exposure, manual. Requests animate unless marked instant. Confirmed exposure uses the animated exposure seal in both modes. |
| Settings | One General group with helmet control, companion animation, hip display, and two optional hotkeys. Animation, departure preparation, exposure handling, timing and the hip placement are built in; no settings or profile file ships. Current formats only; no development migration or compatibility aliases. |

## Where to find details

[Acceptance](ACCEPTANCE.md) lists the remaining gates. Natural walking and
controller feel, continuous motion and audio, broader equipment, ship and station
layouts, and natural long loads remain separate checks.

| Topic | Source contract and recorded evidence |
|---|---|
| Companion | [Implementation](COMPANION_IMPLEMENTATION.md), [native apparel](COMPANION_APPAREL.md), [accepted and rejected runs](archive/COMPANION_VALIDATION.md) |
| Helmet geometry | [Model alignment](HELMET_MODEL_ALIGNMENT.md), [survey](archive/HELMET_FIT_SURVEY.md), [appearance](HELMET_APPEARANCE.md), [female validation](archive/FEMALE_HELMET_VALIDATION.md) |
| Departure | [Sealing](DEPARTURE_SEALING.md), [wall/pass-by evidence](archive/DEPARTURE_VALIDATION.md), [commitment](COMMITMENT.md) |
| Travel and motion | [Airlocks](AIRLOCK_CYCLES.md), [ship exits and recovery](archive/SHIP_EXIT_CHECKS.md), [sampled production motion](archive/MOTION_VALIDATION.md) |
| Tooling | [Game scenarios](../test/game/README.md), [authoring](../authoring/README.md), [packaging](../packaging/README.md) |
| Validation history | [0.2.0 release log](archive/RELEASE_0.2.0_VALIDATION.md), [cleanup validation](archive/CLEANUP_VALIDATION.md), [all archived logs](archive/README.md) |

Older test counts, hashes and installed-profile state describe their named
runs, not the current installation. The prior implementation diary, August
handoff and superseded plans are recoverable in Git at revision `7aa1489`.
Local deployment backups and receipts remain under `build/local-deployment/`.
