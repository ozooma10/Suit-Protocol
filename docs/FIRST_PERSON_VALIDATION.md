# First-person validation

## Revised direction — 2026-10-22

The user now requests equip/unequip effects only, with no overlay or persistent
wearing-helmet effect. The [transient-effect investigation](FIRST_PERSON_EFFECTS.md)
records a separate vanilla colour-pulse/camera preview. It is not an implemented
Suit Protocol feature and does not supersede the rejection below.

## Rejected candidate — 2026-10-22

Commit `a64bee9` builds state-driven contacts, finite enclosed-air clips and a
first-person release tail. Production build and all 166 C++ tests pass. Those
checks do **not** establish a successful first-person experience.

The user rejected the live presentation: it reads as a random sound with no
other effect. The spaced-air approach was not accepted as a physical action cue.
Release gate 1 remains open. This prototype is retained in source for review;
it was staged only in a disposable profile, not installed normally.

Candidate session `20261022-214532-016-SuitCompanion` completed first/third-person
animated cycles and the Automatic instant-fallback recording before rejection.
Recordings have no audio discontinuities or timestamp errors. Correlation finds
the air clip and added release tail in the first-person cycle (0.633 and 0.359),
but this is presence evidence only. The fallback tail is not established by
its recording (0.050); contact templates share material and must not be treated
as independent sound counts. Further lifecycle checks were not run.

The game had exited when cleanup began. The harness closed the failed run and
cleaned its temporary profile/mods. Evidence is under
`build/companion-acceptance/artifacts/20261022-214532-016-SuitCompanion/`, including
`174715713-first-person-candidate.*`, `recordings/`, and
`candidate-audio-matches.json`. No public-release or perceptual acceptance is claimed.

## Before implementation — 2026-10-22

Fresh local background session `20261022-213120-823-SuitCompanion`, using the
hash-validated SPCompanionSeed and its sidecars, then QASmoke. Sarah was dismissed
and disabled in the disposable world to isolate player audio. The normal install
was not replaced. Installed Suit Protocol DLL SHA-256:
`2E8CC316F6DA52B4BA51A3DB3C06C3B6240417DF00C5943053E0BB094A887082`.

Both first- and third-person seal/removal cycles started real helmet scenes and
reached their committed states. Inspected WGC samples retain first-person view
without visible helmet arms; the third-person control shows the helmet motion.
This does not establish first-person skeleton support.

Process-loopback recordings contain both shipped cues. Normalized template
correlation (downsampled to 8 kHz; seal restricted to the first six seconds to
avoid its shared hiss in unseal):

| Recording | Seal | Unseal |
|---|---:|---:|
| First person | 0.587 | 0.532 |
| Third person | 0.544 | 0.427 |
| Automatic instant fallback | 0.077 | 0.075 |

The fallback uses a real drawn-weapon blocker, followed by changing vanilla's
breathable-hide preference. The five-second timeout completed the instant swap;
the log records no player scene and the recording contains no matching cue.
This is the missing audio path; animated first-person sound already works.
All three recordings completed with zero discontinuities/timestamp errors.
Captured software audio is not a subjective mix or physical-speaker assessment.

Evidence: `build/companion-acceptance/artifacts/20261022-213120-823-SuitCompanion/`:
`173329711-first-person-baseline.*`,
`173642088-first-person-baseline-fallback-repeat.*`, `recordings/`, and
`baseline-audio-matches.json`. Reproduce using `test/game/Run-FirstPerson.ps1`
after preparing the disposable QASmoke fixture; analyze with
`test/game/analyze_first_person_audio.py <run-directory>` (numpy/scipy).

An initial fallback attempt timed out because a newly staged Papyrus helper was
not visible through the already-running VFS. Its failure is retained. The repeat
uses the existing `player.cf "Actor.DrawWeapon"` native and observes the blocker
before changing policy. Game shutdown was normal and the harness cleaned its
temporary profile/mods. No source save was modified.
