# Performance pass — 2026-10-22

Starting revision: `64bf5525aa45f07a9f8ae13765fe7c10b4bdeeaa`, clean tree.
Evidence root: `build/performance-20261022/`. `baseline.json` records the branch,
configuration, dependency revisions and dirty state, installed payload manifest,
game/SFSE/dependency hashes, and original build/deployment hashes. Measurement
preceded the source commits; no dependency source changes were made.

The populated Cydonia window improved from **0.5790 to 0.3569 ms per departure
scan (38%)** and **0.0969 to 0.0825 ms per mod tick (15%)** in the matched production
comparison. This saves about 0.22 ms on each scan, approximately five times per
second; a perceptible FPS improvement is not established.

The production change in `RuntimeService::DepartureTarget` filters departure candidates by current parent cell and
six-metre distance before acquiring their base-object `NiPointer`. It preserves
the same native walker, read lock, retained nearby bases, scan frequency,
eligibility predicates, iteration/tie ordering and current-door preference.
Doors are still inspected afresh: there is no persistent door cache, stale
position/lock state, new worker, or publication/teardown path.

The frame service still coalesces to one outstanding Animation Engine API post.
Engine mutations remain in its verified frame drain. Equipment/settings callbacks
enqueue commands; world/load epochs discard stale commands. Scene cues remain
synchronous, actor-root samples remain frame-local, and existing equipment,
model-fit, hair and profile invalidation contracts are unchanged.

## Evidence and prioritization

| Opportunity | Original observation | Decision |
|---|---|---|
| Populated-cell departure nomination | Cydonia: 0.5897 ms/scan without extra instrumentation; 0.6185 ms/scan instrumented, about five scans/s. About 28,300 references acquired base objects each scan. | Move cheap rejection ahead of owning base lookup. Validate actual approach, range, lock/enable changes and travel. |
| Native presentation conditions (`StarfieldRuntime::RefreshHelmetPresentation` / `EvaluateFor`) | Instrumented exterior companion window: 62.120 ms over 5,352 evaluations; most recurring non-scan work. | Retain complete vanilla predicates and per-frame responsiveness. No supported cache invalidation contract justifies reducing these checks. |
| Environment identity and lock waits (`StarfieldRuntime::ReadEnvironmentIdentity`, `RuntimeService::Tick` / `DrainCommands`) | Identity ~0.0002 ms/call; protocol/command locks generally below 0.001 ms. | No change; no meaningful stall demonstrated. |
| Scene/proxy/rig maintenance (`StarfieldRuntime` scene and owned-rig paths) | Completed cold/warm scenes; no >=4 ms measured mod tick in initial scenarios. Rig sync is microseconds. | Retain ownership validation and setup staging. Scene API call timing does not include all later Animation work. |
| Initialization | Private first initialization 15.105 ms, outside the ordinary tick measurement. | Retained as a startup observation; not treated as recurring frame cost. |

## Reproduction and measurement boundaries

Build with the README's XMake/MSVC C++23 `releasedbg` configuration. Additional
zones, fixed latency histograms and scan/queue counters exist only with
`--suit_test_hooks=y`; the deploy target rejects that configuration. The normal
existing aggregate profiler remains unchanged in production. Histogram percentiles
are upper bounds with approximately 9.1% bin spacing, with explicit overflow
counts, fixed storage, no wrapped buffer and no discarded samples.

Start a new background `Test-Companion.ps1` session using the retained
`build/companion-acceptance/seeds/20261022-SPCompanionSeed/SPCompanionSeed.sfs`,
`-Automatic -CockpitCandidate -MotionCapture -CandidateDll <exact DLL>
-CandidateData <repo>/dist`. The candidate data is staged only in the owned test
mod, keeping the installed tuned `profiles.json`. The harness validates the
private save and sidecars, MO2 profile, native handshake and PID/start time.

Run `pwsh -NoProfile -File test/game/Run-Performance.ps1 -Label <label>`.
It captures startup separately, then 20-second exposed idle with/without Sarah,
actual QASmoke arrival and both automatic removals, 20-second stowed idle, three
two-actor seal/removal cycles, Cydonia arrival and 20-second populated-cell idle.
The native scene-handle assertions verify the requested feature ran. Player is
`00000014`, Sarah `00005986`; Constellation helmets `001E2B17`/`00104632`.
Warm motion follows initial completed scenes. "Cold" means a fresh process and
first scene use; OS filesystem caches were not flushed.

Each scenario saves its source, payload identity, settings/INIs, enabled mod list,
native start/end state, log boundaries, scene counts and screenshots. The private
histogram runs also record process/thread CPU deltas and process I/O counters.
These include the entire game/dependency workload and cannot isolate mod CPU or
I/O. Summarize retained reports with `tools/Summarize-Performance.py`.

`RuntimeService::Tick` wall time is work on the engine drain, not rendered-frame
time or FPS. Detail zones nest and may run in synchronous cues outside a tick;
they must not be added to inclusive parents. The dump runs during a tick, so a
phase count can exceed completed ticks by one. Diagnostic polling during motion
is included in both matched runs. Screenshots are outside steady timing windows.
No compilation or ETW tracing ran during matched windows. Both matched pairs had
1920x1080 captures and identical INIs/mod lists after normalizing only the owned
save/profile names (`evidence-audit.json`). The initial exploratory original run
captured 3456x2170, so it is retained for diagnosis but excluded from the matched
production comparison. The original DLL was rerun in a fresh matched session.

## Results

Times below are milliseconds. These are individual matched runs, corroborated
by a separate matched instrumented pair, not statistical confidence intervals.

| Production workload | Original mean tick | Optimized mean tick |
|---|---:|---:|
| Exposed idle | 0.0376 | 0.0391 |
| Exposed with companion | 0.0579 | 0.0590 |
| First QASmoke arrival/removals | 0.0532 | 0.0542 |
| Stowed interior idle | 0.0430 | 0.0417 |
| Warm two-actor cycle 1 | 0.0520 | 0.0521 |
| Warm cycle 2 | 0.0517 | 0.0513 |
| Warm cycle 3 | 0.0527 | 0.0516 |
| Cydonia arrival | 0.1208 | 0.0914 |
| Cydonia idle | 0.0969 | 0.0825 |

Cydonia idle contains 1,255/1,254 completed ticks and 99/100 scans respectively.
Scan means were 0.5790/0.3569 ms; observed maxima were 0.700/0.640 ms. Small
unfavorable control differences (1–1.5 microseconds in exposed/first-arrival
ticks) are retained. The changed scan does not execute in exposed cells; the
instrumented exposed comparison moved in the opposite direction, and the first
original production idle measured 0.0392 ms. This supports ordinary run variation
rather than an identified code regression, but does not establish universal
performance equivalence. Arrival windows also vary in duration and loading work.

The instrumented Cydonia pair independently measured 0.6185 → 0.3943 ms/scan
(36% lower), with 100 scans each. The walker still visited 2,831,940/2,831,816
references, while owning base acquisitions fell from **2,831,940 to 15,200**
(99.46% fewer). This removes atomic reference-count work on the same thread;
it does not move work to another thread. Tick p50 upper bounds were unchanged
at 0.053817 ms; p95 fell from 0.663982 to 0.469506 ms and p99 from 0.724077 to
0.512000 ms. Scan p95 upper bounds fell from 0.724077 to 0.469506 ms. Histogram
overflow was zero; fixed storage does not wrap. All nine profiling windows in
each matched run completed, with 14 real scene starts per run. No measured tick
crossed the profiler's 4 ms threshold. Command batches peaked at one or two in
these workloads; this is not a queue saturation stress test.

The remaining recurring costs are the full loaded-cell walk (still approximately
28,300 references per Cydonia scan) and native presentation conditions. Caching
door lists or condition results would require new invalidation contracts and is
not justified by this pass. Existing filesystem/profile polling, inventory and
model-fit caching did not demonstrate another major recurring cost to remove.

## Validation and identities

- Production C++ tests: 160 passed; private instrumentation tests: 161 passed.
- Python tests: 30 passed. Offline PowerShell harness lifecycle checks and changed
  script parsing passed. Generated model fits: 19 verified; installed fit audit:
  23 corrections and 12 exclusions validated. `git diff --check` passed.
- Production live checks: four nomination groups (near/outside 6 m, lock/unlock,
  disable/enable without cell change), nine automatic follower groups, eight
  lifecycle groups, and seven manual companion groups passed. These include
  unload/reload, deferred cleanup, follower replacement, mode changes during
  motion, real door exit/return/reversal, save/load including both actors moving,
  equipment interruption, external ownership changes and release.
- Private optimized approach checks passed: camera facing away, lateral pass-by,
  a real obstructing wall, and removal of that wall. Native fixture position
  stimuli were used; no keyboard/mouse input was injected.
- Fresh production captures show one hip helmet per actor after warm cycles and
  indoor return, and helmeted actors outside. Sampled manual motion and its
  save/load captures were partly or completely obstructed by Andreja; they do
  not establish full animation or restored-outfit visual acceptance. The native
  state/ownership and actual save/load checks passed separately.

Run artifacts are under `build/companion-acceptance/artifacts/`:

| Run ID | Role |
|---|---|
| `20261022-190233-271-SuitCompanion` | Exploratory original; resolution mismatch; WPR failure retained |
| `20261022-191043-056-SuitCompanion` | Matched instrumented original |
| `20261022-191503-032-SuitCompanion` | Matched instrumented optimized; eligibility and approach |
| `20261022-192351-124-SuitCompanion` | Corrected matched production original |
| `20261022-192837-391-SuitCompanion` | Matched production optimized; full regression checks |

DLL SHA-256 identities (copies retained in the evidence root):

| Artifact | SHA-256 |
|---|---|
| Original production build | `EF46037D8787C292288C9607A8578EC1C76037AF4590ECB0D622811381237AC6` |
| Instrumented original | `E57E0308ED81B2DE08683FD668AA4ABCBA9FAA983E58C1080EDAA4BD6D2FF2AA` |
| Instrumented optimized | `B3BF1F3346BDC62928DC3CE7FF3A2155B8AD0DC465920DBFE7CEB4C2D57763D8` |
| Tested/deployed production | `2E8CC316F6DA52B4BA51A3DB3C06C3B6240417DF00C5943053E0BB094A887082` |
| Previously installed production | `86C60046AD4B24C3CCDE6FA4732252AC1F9044889847BDA9131675D609C8C1A8` |

The previously installed DLL differed from the clean source build; measurements
compare the recorded source baseline to the change, not that older installation.
Full dependencies, payload/settings identities, source snapshot, parsed timing
JSON, raw logs, scenario sources, images, save sidecars and audit receipts remain
in the two evidence directories. Game 1.16.244.0 / SFSE 0.2.21, OSF Animation 1.5,
and the private Settings/harness DLL identities are recorded there. The private
Settings build differs from the normal installed Settings DLL; normal-profile
compatibility beyond the existing API contract was not separately replayed.

## Retained limitations and failed attempts

The separate WPR CPU/FileIO attempt failed with `0xc5585011` (profiling privilege
unavailable); `wpr-start.txt` and the failed diagnostic report are retained. No
ETW trace was produced and no system policy was changed. Allocation stacks,
system-wide scheduler waits and rendered-frame timing are therefore unmeasured.
Do not infer an FPS or whole-game CPU improvement from the mod timings.

Long-duration soak, arbitrary third-party door mutations/content, every helmet
asset/body variant, continuous motion, audio and physical input acceptance were
not covered. The full walker remains fresh on each scan, and no cache or new
cross-thread publication was introduced. Some native snapshots report the game
in the foreground after launch; no explicit focus/recovery calls were used.

## Deployment and cleanup

After the owned game exited normally, `Deploy-Verified.ps1` held the shared runner
lock, checked production configuration and the exact tested DLL, backed up every
existing file in `C:/Modding/Starfield/MO2/mods/Suit Protocol`, and ran the canonical
`xmake build -y suit-protocol-deploy`. All 22 deployed source files matched;
seven installed files changed because the starting installation lagged the
repository payload (DLL/PDB, native PSC/PEX, settings schema, settings and example
profiles). The same repository payload was staged in the private test runs.
The user's tuned `profiles.json` and other non-target files were preserved.
`deployment.json` records every before/after hash; `deployed-before/` holds the
verified backup. The installed files were unchanged from the initial baseline
until this deployment.

Configuration remains `releasedbg`, `build/revival`, `suit_test_hooks=false`.
Production DLL inspection found none of the private histogram/counter/test-hook
markers. Instrumented binaries remain only in ignored evidence/build folders.
All five owned sessions are closed; 20 temporary MO2 directories were removed,
and five disposable save directories were hash-verified into per-run
`save-evidence/` archives before removal. Original seed/save sidecars were
unchanged. `cleanup.json` and per-run ownership journals record cleanup.
The pre-existing harness dirty files were preserved; CommonLibSF remains clean.
No push, tag or publication was performed.
