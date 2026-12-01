# Cleanup runtime validation — 2026-10-22

The deployed cleanup passed the completed player/Sarah fitting and lifecycle
checks below. No fitting defect was reproduced in the inspected frames. Testing
stopped at the user's request during the additional automatic follower run.
This is sampled visual and native-state evidence, not continuous-motion acceptance.

## Exact payload

Runtime source: `7099c50`, production build with `suit_test_hooks=false`.
Later harness changes do not change the installed DLL. Concurrent native helmet
spring work in the checkout was neither built nor qualified by this run.

| Payload | SHA-256 |
|---|---|
| Suit Protocol.dll | `65E6E5109368B2E770BD470FE57E474C768B95BA4109A74BB8F75D467DA501FB` |
| OSF Animation.dll | `1134F5777A5DB007EAAF2946266DFF8BECACB9FFE573820B1656B7E185DBBE8C` |
| suitprotocol.osf.json | `3B797ADCE9EA90B85D03485196917B7908CFDF1CE452FD722F947FBFCAA04588` |
| Tuned profiles.json | `3D250D1361D4DAF3B07410DDEBB2D6B0681E3B2A91BD477295B738CFC35A47FF` |

Starfield 1.16.244.0; background native commands and WGC captures, no injected
input or focus recovery. Each session used a private MO2 profile, private saves,
and a copy of the retained `20261021-002920-356-SuitCompanion` Save6 fixture.
Original save/sidecar hashes remained unchanged in the completed lifecycle run.
Both owned games closed normally with exit code zero; temporary MO2 folders were
cleaned and MO2 was reopened on Default.

## Completed checks

Artifacts are under `build/companion-acceptance/artifacts/`.
Main run: `20261022-051621-488-SuitCompanion`.

| Evidence | Result |
|---|---|
| `011808790-companion-regression.json` | Seven lifecycle groups passed: exposed refusal, Sarah cycle, overlapping actors, independent release, save/load during motion, equipment interruption, native/external hide release. |
| `012257906-helmet-reattachments.json` | All four helmet-pair groups passed: 32 scene/actor fit checks and 64 successful fit applications. Overall attempt failed afterward on final external-policy fixture setup; that failure remains recorded. |
| `013106219-helmet-reattachments.json` | Corrected first-pair repeat and remaining player routes passed: 11 scene/actor fit checks and 25 applications, including two repeated holds. |
| `cleanup-visual-review.json` | Lists the 27 inspected captures, observations, excluded camera attempts and measured capture intervals. |

Player `00000014` and Sarah `00005986` each used all four measured cases:

| Armor | Form | Fit ID |
|---|---|---|
| Constellation | `001E2B17` | `bafccd400b70` |
| Cydonia Assault | `0003B424` | `e2001f76ba3b` |
| Deimos Miner | `00026BF0` | `68f94d9ef0b6` |
| Broken Constellation | `002EDE9C` | `bc78f6cee2e0` |

The pair matrix checks removal, stow, reseat and countermand while both actors
hold their own helmets. Expected fit IDs and cue counts are matched to each
actor's scene handle. The final player checks add `head_to_stowed` and repeated
`hold`, covering all five base routes across the completed checks.

Inspected head-lift, hand, hip, reseat and countermand samples showed no duplicate
shell, doubled fit correction, cross-actor appearance change or progressive hold
drift. Cydonia/Deimos/broken-shell appearances persisted through attachment
changes. Sampled companion captures also showed hair and native helmet restoration.
Capture spacing was approximately 452–743 ms; intervening frames, fine clipping
and body-occluded surfaces remain unqualified. Pair 0's poor camera framing in
the matrix run was excluded and replaced by the final repeat's usable captures.

## Issues fixed and retained failures

- `a90a953`: the shared harness's `Session` selector collided with the native
  harness's script-scoped session object, and strict mode rejected an unset
  `SuitCheck`. Renamed the selector to `FixtureBackend`, guarded initialization,
  and added the matching offline regression checks. Live execution then worked.
- `6098517`: added `Run-HelmetReattachments.ps1` and its four measured cases.
  During development, corrected the capture timeout to the helper's supported
  limit, preserved the working camera, and cleared manual override before the
  external-policy route. Reconciliation clears the diagnostic environment, so
  the fixture must restore breathable state afterward.
- Attempts `012208705`, `012257906` and `012805841` retain their failures and
  captures. Successful earlier groups are not a claim that the entire attempt
  passed. No production fitting change was needed from the observed results.

## Interrupted follow-up and remaining coverage

Automatic run `20261022-053544-273-SuitCompanion` was stopped at user request.
Seven groups emitted PASS before interruption: enrollment, breathable arrival,
the shared arrival stagger, waiting release, resume/player-environment isolation,
automatic save/load and dismissal release. `interrupted-scenario.json` records
the partial outcome; there is no completed follower-scenario pass. Explicit
release and replacement checks did not complete, and held-dialogue was not run.

Natural controller/hotkey use, continuous motion/audio, broader body/equipment
coverage, fresh dialogue/combat checks and travel/airlock/cockpit scenarios remain
outside this run's completed coverage. See [acceptance](../ACCEPTANCE.md).
