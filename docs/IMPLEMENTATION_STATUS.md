# Implementation status

Updated 2026-12-07. Suit Protocol 0.2.0 is an unreleased third-person and
first-person animated helmet mod.

## Release state

The last packaged 0.2.0 ZIP (`packaging/out/Suit Protocol v0.2.0.zip`) was
staged on 2026-11-30 and verified against a clean Cydonia test installation, and
the maintainer confirmed that the game-derived motion clips and edited foley can
ship. [Asset notices](../THIRD_PARTY.md) · Hashes, receipts and playtest
results: [0.2.0 release log](archive/RELEASE_0.2.0_VALIDATION.md)

`master` has advanced significantly since that ZIP:
- Rebuilt automatic policy around `AutoPolicy` and removed legacy Papyrus
  airlock hooks (`RequestKind`: `0` automatic, `1` manual).
- Added full first-person equip/removal animations and retimed sounds via OSF
  Animation's native first-person skeleton runtime (no extra ESM, no placeholder
  files, no runtime disk writes), working while walking, sneaking, and looking
  around.
- Expanded companion support to all active human followers (including
  multi-follower parties such as *The Gang's All Here*) and mirrored player
  manual toggle overrides in Automatic mode.
- Added 57 shared hand-grip presets, 9 reviewed vanilla carry fits
  (`HelmetFits/60-vanilla-reviewed.json`), Helmet Studio authoring, integrated
  suit & hidden-spacesuit exclusions, grounded helmet-space wrist locking for
  3P Lin/Heller equip and 1P lifts, female-to-male preset fallback, and runtime
  ground-model auto-centering / parametric hand sizing / bulky-shell hip
  clearance for unmatched helmets.
- Migrated to Address Library / canonical CommonLibSF plugin style and
  optimized per-frame runtime tick, SEH reads, and fade batches.

Two items remain before the first public release:

- Make the required OSF dependencies available to players: **OSF Animation
  2.0.0+** (providing Scene API 2.0, Engine Services API 1.0, Persistence API
  1.0, and `OSF_RegisterClipPoseV1`) and **OSF Settings 1.2.0+**.
  [Animation releases](https://github.com/ozooma10/osf-animation/releases) ·
  [Settings releases](https://github.com/ozooma10/osf-settings/releases)
- Run a fresh clean-install playtest on the rebuilt `0.2.0` release archive with
  the published OSF Animation and OSF Settings builds, including:
  - Third-person Cydonia doorway + multi-follower check with a physical
    controller (head, hair, and hip clearance from close side and rear views;
    Lin and Heller equip audio).
  - First-person equip/removal, mid-motion reversal, and camera-switch checks.
  - Spot-checks of grounded equip wrist locking on Constellation, bulky-helmet
    hip clearance (e.g. Hyper Padded / Extreme Temp Entry), and an unmatched or
    modded standalone helmet.

## Implemented behavior

| Area | Current contract |
|---|---|
| Third-person presentation | The real helmet stays equipped. Five base routes and two Heller equip variants move its visual between head, hand, and hip using six clips. Cue-gated commit, countermand, interruption, and world-reset cleanup. |
| First-person presentation | Native OSF Animation first-person scenes (`suitprotocol.helmet_1p_equip`, `suitprotocol.helmet_1p_remove`) play retargeted removal (~4 s) and equip (~5 s) motions on Starfield's first-person arms with live `OSF_RegisterClipPoseV1` grip adjustment and retimed helmet sounds while walking, sneaking, and looking around, carrying the equipped helmet on the first-person depth layer with material swaps and matching hand grip. |
| Automatic mode | `AutoPolicy` observes vanilla preference and each actor's environment. Motion waits for a clean window; bounded timeout or exclusion uses the instant swap. Integrated suits and hidden settlement spacesuits are left to vanilla. |
| Commitment | A cue-confirmed animated state gets a built-in 2 s settle. Manual requests, exposure, and real area changes bypass it. Loading, stagger, and commitment pause the deferral clock. |
| Fitting and grips | 19 native ground/worn pairs (49 base-game armor records), 9 reviewed vanilla catalog pairs (including Mark I and official add-ons), and 57 bundled hand-grip presets. Unmatched standalone helmets use runtime ground-model auto-centering, parametric hand sizing, female-to-male preset fallback, and bulky-shell hip clearance. |
| Companions | All active human followers wearing standalone helmets, each with independent runtime, protocol, and save ownership. Waiting/dismissal/replacement, unloaded cleanup, saved restoration, and bounded roster recovery. Matching safe-air motions stagger by 2 s; player manual toggles mirror to followers. |
| Dialogue & Photo Mode | An already-held committed pose pauses through dialogue and resumes at its original speed. Opening Pause/Photo Mode freezes active third-person motions and carries for the player and companions until closed. Dialogue and Photo Mode do not start new motion. |
| Carry helmet | Optional **Carry helmet** hotkey toggles continuous under-arm helmet carrying while walking, idling, or talking; pressing again animates cleanly back to the hip, and sealing/toggling seals straight from the hand. |
| Airlocks and ships | Occupied outward airlock cycles hold sealing until confirmed return. Cockpit Exit Ship seals instantly for confirmed exposed travel; Get Up and breathable/docked travel do not. Following-companion arrival recovery is bounded. |
| Requests | Two kinds (`0` automatic, `1` manual). Requests animate unless marked instant. Confirmed exposure seals in both modes. |
| Settings | One General group with helmet control, companion animation, hip display, and two optional hotkeys. Timing and default hip placement are built in; no `profiles.json` ships. Current formats only; no development migration layer. |

## Where to find details

[Acceptance](ACCEPTANCE.md) lists the full offline and live gates.

| Topic | Source contract and recorded evidence |
|---|---|
| Companion | [Implementation](COMPANION_IMPLEMENTATION.md), [native apparel](COMPANION_APPAREL.md), [accepted and rejected runs](archive/COMPANION_VALIDATION.md) |
| Helmet geometry & grips | [Helmet grips](HELMET_GRIPS.md), [vanilla fits](VANILLA_HELMET_FITS.md), [model alignment](HELMET_MODEL_ALIGNMENT.md), [appearance](HELMET_APPEARANCE.md), [female validation](archive/FEMALE_HELMET_VALIDATION.md) |
| First person | [First-person playback and checks](../test/game/first-person/README.md) |
| Travel and motion | [Airlocks](AIRLOCK_CYCLES.md), [commitment](COMMITMENT.md), [ship exits and recovery](archive/SHIP_EXIT_CHECKS.md), [sampled production motion](archive/MOTION_VALIDATION.md) |
| Tooling | [Game scenarios](../test/game/README.md), [authoring](../authoring/README.md), [packaging](../packaging/README.md) |
| Validation history | [0.2.0 release log](archive/RELEASE_0.2.0_VALIDATION.md), [cleanup validation](archive/CLEANUP_VALIDATION.md), [all archived logs](archive/README.md) |

Older test counts, hashes, and installed-profile state describe their named
runs, not the current build. The prior implementation diary, August handoff, and
superseded plans are recoverable in Git at revision `7aa1489`. Local deployment
backups and receipts remain under `build/local-deployment/`.
