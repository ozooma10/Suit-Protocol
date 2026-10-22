# First-person validation

## Normal-install feedback and retuning — 2026-10-22

The user reported **no visible effect** after trying the initial pulse in their
normal Default MO2 profile. The preserved session log shows actual first-person
pulses: removal at 18:42:05.809, equip at 18:42:13.207 and removal at 18:42:18.640,
with normal cleanup after each. The first automatic equip was in third person
and suppressed; several early manual requests were cancelled before contact.
Those do not explain the completed first-person attempts. No obvious loose
photo-mode LUT replacement or colour-grading INI override was found in the active
setup. The log proves application, not what the user could see.

Commit `709e92e` raises the peaks from 0.08/0.04 to 0.20/0.14 and adds a 60 ms
peak hold before smoothstep decay. Total equip/removal durations are now
0.35/0.28 seconds. The native strength cap follows the same core maximum so the
new peak cannot be clipped back to the old value on the next frame. Production
build and all 170 C++ tests pass, including peak hold, fade and reversal timing.
No overlay, blur, obstruction, camera movement or persistent effect was added.

The original tuning did not pass perceptual acceptance. Its scoped rendering
results below remain valid but do not establish a successful player-facing
action. Feedback evidence: `build/first-person-user-feedback/20261022-no-visible-effect/`.

The retuned production DLL was tested in fresh private session
`20261022-224525-878-SuitCompanion`, native session
`D888BD92-4D2E-41F3-8538-17F9EBE32AC4`, SHA-256
`51A4CEA92450070CD8B76C5D019821DC6B6933C7923D632A8962234C74E1FEEE`.
Pinned seed and sidecars matched the earlier hashes. Live animated/instant
first-person, third-person suppression, reconciliation/idle, Automatic fallback
and same-form isolation checks passed again. The native pulse lasts 0.350–0.367 s
on equip and about 0.283 s on removal, including next-frame scheduling.

In the same stationary QASmoke sample, peak blue-minus-red changes increased
from 4.79/2.29 to 12.18/8.45 RGB units for equip/removal. Restoration error stayed
below 0.0022 without a peer filter and 0.0058 with one. Captured release-tail
correlations are 0.321 for animated first person and 0.529 for the fallback,
with zero audio discontinuities/timestamp errors.

The new lighting runner records both instant pulses inside the dim, warm Lodge
and outside its actual door at night. Inspected captures show the transient cool
change and return without an overlay or camera displacement. Native start/stop
counts pass in each. Moving actors, foliage and exposure changes make these
views unsuitable for the stationary-room equality threshold; their colour
summaries use a 1.0 detection threshold and are review aids, not assertions.
These samples still do not prove readability everywhere or perceptual acceptance.

Evidence in that run: `184653740-helmet-pulse.*`,
`184742607-first-person-pulse.*`, `184846963-helmet-pulse-lighting.*`, recordings,
`pulse-colour-results.json`, `lighting-colour-review.json` and
`184742607-pulse-audio-matches.json`. Core and harness tests pass. The revised
effect still needs the user's normal-play retry.
The private game closed normally with exit code zero and temporary MO2 state was
cleaned up. The revised DLL was then deployed to the normal Suit Protocol mod
and matched the tested hash; existing `profiles.json` and MO2 metadata were
preserved.

## Initial implemented pulse candidate — 2026-10-22

The approved scope is equip/unequip effects only. Commits `24c3431`, `58e9668`
and `db139f1` implement and qualify a brief colour pulse, remove periodic air,
and preserve committed contacts/release tail. Nothing remains while sealed.
The production build and all 170 C++ tests pass, as do the offline harness tests.
Core coverage includes animated and instant commits, failed scenes, envelope
timing, rapid reversal, suppression/adoption/reset, uncommitted interruption and
backend refusal without retries.

Fresh local disposable session `20261022-222716-923-SuitCompanion` loaded the
hash-validated SPCompanionSeed and sidecars, then QASmoke. Sarah was dismissed
and disabled to isolate player output. Native session
`9EBEDFFD-B4C3-45D7-8466-7A2113502F5A`, Starfield 1.16.244.0, candidate DLL SHA-256
`874F1FD68A0C9DDC3E8E71E2533AE382FD471D3178AB434AE197901CACD2D3AC`.
The process's loaded module path and `effective-dll.json` agree on the private
harness mod. The normal installation was not replaced.
The owned game closed normally with exit code zero; the harness cleaned its
registered temporary profile/mods and retained the recordings.

| Live check | Result |
|---|---|
| First-person animated equip/removal | Two pulses at committed contacts; native cleanup after about 0.233 s / 0.166 s (next-frame scheduling). |
| Explicit instant equip/removal | Two completed pulses. |
| Automatic drawn-weapon timeout | One removal pulse and release audio; no player scene. |
| Third-person animated and instant cycles | No pulse. |
| Reconciliation, return to first person, 12 s idle | No pulse or periodic scheduler. |
| Another active application of the same vanilla modifier | Both pulses render and remove themselves; the pre-existing filter remains. |

Timestamped WGC recordings were inspected before/peak/after. The stationary
central sample returns within 0.0029 RGB units of its neutral baseline and within
0.0047 of its pre-existing filter baseline (0–255 scale). The animated cycle
returns within 0.0012. The drawn-weapon fallback also shows one brief colour
change; idle weapon motion prevents using that view for the same pixel equality
threshold. These are restoration checks in one bright room, not a general
readability guarantee. No overlay, border, authored blur or camera movement was
added.

The longer repeat `183305288-first-person-pulse` records the full release tail:
normalized correlation 0.359 for both animated first-person removal and the
Automatic fallback. Seal/unseal contacts are also present. Their templates
share material, so their correlation peaks must not be counted as independent
sounds. All recordings completed with zero audio discontinuities or timestamp
errors. Software capture does not qualify physical-speaker timing or subjective
mix quality. Earlier shorter recordings cut off the tail and cannot establish
its absence.

Evidence under `build/companion-acceptance/artifacts/20261022-222716-923-SuitCompanion/`:

- `182837827-helmet-pulse.*`, `183305288-first-person-pulse.*` and per-check logs;
- `recordings/182837827-pulse-*` and `recordings/183305288-pulse-*`;
- `pulse-colour-results.json`, `animated-fallback-colour-results.json`, individual
  `pulse-review.png` sheets and `183305288-pulse-audio-matches.json`.

Remaining acceptance: dark interiors/bright exteriors, moving targets, actual
aiming/combat/menu/photo-mode interruption and load during the sub-second pulse,
plus whether the combined action feels right to the user. Core cancellation
tests and native pointer ownership do not substitute for those live checks.
Release gate 1 remains open for that acceptance, not implementation.

Retained failed attempts: `20261022-221830-396-SuitCompanion` ran the installed
baseline because the helper ignored an explicit candidate outside specialized
fixture flags. `58e9668` fixes staging and records the effective DLL hash.
`20261022-222203-737-SuitCompanion` and `20261022-222435-726-SuitCompanion` loaded
the candidate but rejected the native lock fence; no native pulse ran. Static
reinspection proved the manager uses recursive `BSSpinLock`, and `db139f1`
corrects that adapter. Those runs are failed evidence, not visual passes.

## Rejected candidate — 2026-10-22

Commit `a64bee9` builds state-driven contacts, finite enclosed-air clips and a
first-person release tail. Production build and all 166 C++ tests pass. Those
checks do **not** establish a successful first-person experience.

The user rejected the live presentation: it reads as a random sound with no
other effect. The spaced-air approach was not accepted as a physical action cue.
Release gate 1 remained open. That prototype is retained in Git history; its
periodic air has since been removed. It was staged only in a disposable profile,
not installed normally.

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
