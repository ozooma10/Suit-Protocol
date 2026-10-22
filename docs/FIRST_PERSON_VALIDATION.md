# First-person validation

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
