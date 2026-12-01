# Implementation status

Updated 2026-11-30. Suit Protocol 0.2.0 is an unreleased third-person mod.

## Final 0.2.0 archive

The [final 0.2.0 ZIP](<../packaging/out/Suit Protocol v0.2.0.zip>) is staged
locally. It contains 24 files and is 727,988 bytes. Its SHA-256 is
`45cf09a1faf44fceb64472eae708627671fe452b55f43ac01dee204834a11d29`.
All 23 files other than the README match the clean Cydonia test installation
byte-for-byte, including the native DLL, four compiled scripts and scene data.
The packaged README now contains installation instructions and links to the
license and notices bundled alongside it. [File hashes](../build/final-release-0.2.0/verification.json)

The regular MO2 installation now contains the same doorway-fix DLL that passed
five Cydonia round trips with Sarah. Its SHA-256 is
`e2442acde7f1ba9bf10adbfa5dad0cf3cb454a2e8e70ebbeda0dd73602f1c144`.
The installer verified 23 files byte-for-byte against the ZIP, retained the local
`profiles.json` with the same placement values, and refreshed the matching debug
symbols. The previous DLL, scripts and symbols are in the deployment backup.
[Deployment receipt](../build/local-deployment/20261130-doorway-fix/receipt.json)

Three items remain before the first public release.

- Make OSF Animation 2.0 available to players. The published Animation release
  is 1.4.0. Published OSF Settings 1.1.2 already passed the clean installation
  test. [Animation releases](https://github.com/ozooma10/osf-animation/releases) · [Settings releases](https://github.com/ozooma10/osf-settings/releases)
- Resolve distribution of the three game-derived animation clips and three
  edited WAVs in the ZIP. Their notices document local use. Confirm a basis
  for redistribution or replace the affected files. The two equip cues already
  play directly from the game. [Asset notices](../THIRD_PARTY.md)
- Run the final third-person presentation check with a physical controller.
  Watch head, hair and hip clearance from close side and rear views and listen
  to the native Lin and Heller equip cues in game. The fixed build already has
  keyboard doorway, companion stow and weapon-interruption evidence.
  [Release scope](DESIGN.md#roadmap) · [Doorway results](#november-30-doorway-fix)

## First release

On November 30 the playtest replaced the older MO2 DLL and schema-2 scene
that had failed to initialize earlier that day. The disposable game loaded
the packaged Suit Protocol DLL with OSF Animation 2.0.0.0 on Starfield
1.16.244.0. It connected to Engine Services 5.0 and Scene API 3.0 and
initialized in Automatic mode with companion animation enabled. Deployment
preserved the existing tuned profile, whose parsed placement values match the
packaged defaults, and backed up the changed files. [Deployment receipt](../build/local-deployment/20261130-doorway-playtest/receipt.json)

The [November 30 local playtest ZIP](<../packaging/out/Suit Protocol v0.2.0-playtest-20261130.zip>)
passed 156 native tests, 29 Python tests, the offline PowerShell harness and
the 15-node scene generator check. All four Papyrus scripts compiled. The
archive contains 24 files, including every clip and WAV referenced by the scene.

| SHA-256 | November 30 playtest |
|---|---|
| ZIP | `220f5a29d7c7675a96eb538350519cb352207dfcb02a6732a424155dcb8ccc4c` |
| DLL | `93fa45db7b2bd7de8155fbca24803c401d043da71308a0aaa2557a325d4013b7` |
| Installed schema-3 scene | `268e1fa339e89fbab12205e78ad5107ae683777a86fb5e54417a24b894a74e7d` |
| Preserved MO2 profile | `602095d993268de8c96d8af765a79e291fbd53e2008c76d64f4fd569be158394` |

The October 23 stationary Constellation recording shows complete Lin and Heller
equip and removal cycles with a visible hip helmet at the end. It used loose
equip audio. The candidate plays those two events from the game's sound bank.
The October 28 face-clearance experiment stayed out of the candidate after a
worse visual review and an interrupted in-game retry. [October recording and
evidence](HELMET_AUDIO_COMPARISON.md) · [Clearance review receipt](../build/helmet-face-clearance-v3-20261028/review-status.json)

The November 30 Cydonia test used a scripted 3 m player approach inside the
city. The game handled both load doors and Sarah followed through them as the
active companion. On the recorded departure, the player used Heller's equip
motion and Sarah used Lin's 2.007 seconds later. Both finished sealing before
the door opened onto Mars. Back inside, Sarah started removing her helmet
2.008 seconds after the player. Both settled unsealed. The return camera gave
little coverage of Sarah's final transfer to her hip. The video combines the
second departure and first return from the same disposable session. [Doorway
video](<../build/doorway-playtest-20261130/review/Doorway with Sarah.mp4>) · [Outbound result](../build/doorway-playtest-20261130/session/artifacts/20261130-213524-341-SuitCompanion/164454939-doorway-Out.json) · [Return result](../build/doorway-playtest-20261130/session/artifacts/20261130-213524-341-SuitCompanion/164223575-doorway-Back.json)

Later on November 30 a fresh MO2 profile loaded all 24 files directly from the
same ZIP. Each installed file matched its archive entry, including the default
fit profile. The game loaded OSF Animation 2.0 and the published OSF Settings
1.1.2 with Suit Protocol's defaults. [Clean-install receipt](../build/clean-sarah-20261130/session/artifacts/20261130-222159-029-SuitCompanion/clean-install.json)

On a continuous keyboard walk toward the Cydonia exit, the player and Sarah
both finished sealing before activation. A stop-start approach also tested
the fallback path, with both helmets going on after arrival. On the filmed
return, Sarah followed through the load door, started removal 2.006 seconds
after the player, lifted the helmet clear of her hair and stowed it visibly
on her right hip. The fixed camera and stationary filming mark were applied
after arrival. No mid-shot position corrections were needed. [Departure](<../build/clean-sarah-20261130/review/Walking out of Cydonia.mp4>) · [Sarah's return](<../build/clean-sarah-20261130/review/Sarah stows her helmet.mp4>) · [Handoff frames](<../build/clean-sarah-20261130/review/Sarah helmet handoff.jpg>)

On a separate return the player drew the equipped Eon about 3.8 seconds into
removal. The active scene ended, the player's hair was visible, and one helmet
settled on the hip. Sarah's overlapping removal stopped before her helmet
came off. Her fallback counter then increased by one and her final dump showed
the helmet on her hip. [Draw footage](<../build/clean-sarah-20261130/review/Drawing the Eon during removal.mp4>) · [Actor observations](../build/clean-sarah-20261130/session/artifacts/20261130-222159-029-SuitCompanion/173237031-doorway-Interrupt-observations.jsonl)

The first clean-profile build exposed a player phase bug on exterior arrival.
On one departure the strict check timed out after 40 seconds with the phase
still `RECONCILING`. The stable, desired and visible states all read `SEALED`,
and the next indoor removal worked. A separate departure reached `SEALED` in
all four fields. Physical controller input, close side and rear clearance,
and a listening check for the native equip cues remain open. [Exterior timeout](../build/clean-sarah-20261130/session/artifacts/20261130-222159-029-SuitCompanion/172905995-doorway-Out.json) · [Settled exterior result](../build/clean-sarah-20261130/session/artifacts/20261130-222159-029-SuitCompanion/173210890-doorway-Out.json) · [Acceptance checklist](ACCEPTANCE.md)

Public distribution also needs a compatible Animation download. On November 30
both public pages listed 1.4.0. The asset notices document local use of the
three game-derived helmet motion clips and three handling/removal WAVs. Their
distribution basis needs confirmation before uploading those files. [Animation
releases](https://github.com/ozooma10/osf-animation/releases) · [Nexus listing](https://www.nexusmods.com/starfield/mods/17457) · [Asset notices](../THIRD_PARTY.md)

### November 30 doorway fix

An ordinary load door could leave the player in `RECONCILING` until the next
helmet change. Sampling a loading frame suspended the hip prop and set that
phase. If the player had already sealed, the destination's policy was already
satisfied and no scene ran to settle the phase. The first gameplay tick now
resumes the committed phase and hip visibility while preserving a newly queued
arrival request. A full save load still adopts its own equipment state.

The [fixed 0.2.0 ZIP](<../packaging/out/Suit Protocol v0.2.0-doorway-fix-20261130.zip>)
passed all 158 native tests, 29 Python tests and the offline harness. All 24
installed entries matched the ZIP in a fresh MO2 profile running Starfield
1.16.244.0, OSF Animation 2.0 and the published OSF Settings 1.1.2.
ZIP SHA-256 is `ec821567c68968dc2bf630eb58a3089063b172a53b9fde4bacf92aeae8f6e793`.
[Installation receipt](../build/doorway-fix-20261130/session/artifacts/20261130-225309-211-SuitCompanion/clean-install.json)

Five consecutive Cydonia round trips passed. On each departure both actors
sealed before the door and remained sealed on Mars. All 18 checks over a
47.2-second exterior stay found the player sealed with no active or pending
request and Sarah sealed in the same cell. The game sampled the loading screen
on one return only. The native regression test forces a loading tick on a
pre-sealed departure and reproduces the old failure. A preliminary walk
stopped 3.55 m from the door, outside the 3 m trigger. On that pass both
actors sealed after arrival.
[Exterior samples](../build/doorway-fix-20261130/session/artifacts/20261130-225309-211-SuitCompanion/175715596-exterior-stability.json) · [Departure footage](<../build/doorway-fix-20261130/review/Cydonia departure.mp4>)

On the filmed return Sarah lifted the helmet off her head and stowed it on
her hip. On a separate return the player drew the equipped Eon during active
removal. The player settled unsealed with no pending request or held helmet,
and Sarah finished stowing hers. The game exited normally and MO2 returned
to the Default profile. The original save, co-save and preferences matched
their pre-test hashes.
[Sarah's return](<../build/doorway-fix-20261130/review/Sarah returning to Cydonia.mp4>) · [Weapon draw](../build/doorway-fix-20261130/session/artifacts/20261130-225309-211-SuitCompanion/180043027-doorway-Interrupt.json)

## Implemented behavior

| Area | Current contract |
|---|---|
| Helmet presentation | The real helmet stays equipped. Five base routes and two Heller equip variants move its visual between head, hand and hip using six clips. Cue-gated commit, countermand, interruption and world-reset cleanup. |
| Automatic mode | Vanilla preference and each actor's environment determine the target. Motion waits for a clean window; permanent fitting gaps or a bounded timeout use the instant swap. |
| Commitment | A cue-confirmed animated state gets a built-in 2 s settle. Manual/critical requests bypass it. Loading, stagger and commitment pause the deferral clock. |
| Fitting and appearance | 19 measured ground/worn pairs, covering 49 surveyed armor forms. Native sex-aware selection; identity-based fit on every attach cue, material application once per clone. Unmeasured female models and approximate fits remain unsupported. |
| Companion | One active human follower, independent runtime/protocol and ownership. Waiting/dismissal/replacement, unloaded cleanup, saved restoration and bounded roster recovery. Matching safe-air motions stagger by 2 s. |
| Dialogue | An already-held committed pose pauses through dialogue and resumes at its original speed. Dialogue does not start new motion. |
| Departure | Sustained approach plus confirmed destination and clearance; no camera targeting. Cancellation withdraws queued work while started motion completes. |
| Airlocks and ships | Occupied outward airlock cycles hold sealing until confirmed return. Cockpit Exit Ship seals instantly for confirmed exposed travel; Get Up and breathable/docked travel do not. Following-companion arrival recovery is bounded. |
| Settings | One General group with helmet control, companion animation, hip display, and two optional hotkeys. Animation, departure preparation, exposure handling, and timing are built in. Current formats only; no development migration or compatibility aliases. |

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

## Earlier runtime evidence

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
