# Suit Protocol correctness and performance review, December 8, 2026

The reviewed baseline was `93af0fe`. The runtime fixes are in `297b04a`. The optimized DLL loaded in the private Starfield 1.16.244.0 fixtures had SHA-256 `4DD5EB155B99FB74B9095F65FE9ECD629B106A607B0548DB619582A10F59D04F`. The fixture recorded the loaded module and staged file hashes. All times below are milliseconds on the test machine.

## Findings and regression coverage

| Path | Finding and change | Verification |
| --- | --- | --- |
| Scene start and cancellation | A throwing start could leave the protocol buffering callbacks indefinitely. Canceling a queued held-to-head equip could also lose the held helmet. Both failure paths now restore ownership and accept the next transition. | Both regression cases failed against the original protocol and passed against the fix. |
| Renderer and reload | A failed first-person geometry re-registration could appear successful on the next update. Loading could leave a surviving prop scaled down or bound to a private model. The runtime retries registration and checks root and world identity before cleanup. | Native lifecycle tests and two live reloads. One interrupted an uncommitted first-person equip. The other interrupted the actual 0.30-second fade after renderer binding. The private model was released, the saved unsealed state restored, and the replacement equip committed and ended normally. |
| Helmet placement | An uncataloged geometric fit ran synchronously. A 560-vertex synthetic shell took 17.5 ms p95 on the frame thread. One bounded worker now solves owned vertex data. Active handoffs keep their placement and later scenes pick up the result by model pair. | Worker tests cover destroyed source resources, overlapping submissions, exceptions and single consumption. The live Ground Crew case required the completed fit to be applied to the player's scene. |
| Asset limits | A multipart helmet could exceed the intended vertex limit in aggregate. Collinear shells could yield an undetermined rotation. The fitter now bounds aggregate inputs and rejects these ambiguous fits. | Native mesh and grip fixtures exercise limits, exact fits, geometric fits and fallbacks. |
| Policy, settings and airlocks | Manual mode could leave the actor unsealed in vacuum. Ordered settings updates, unsafe manual requests, disabled triggers and repeated active-chamber scans were also reviewed and corrected. | Policy tests, live Cydonia–Mars door travel, an instant removal request in vacuum and a successful removal after return. |

## Measured costs

| Private gameplay workload | Ticks | p99 upper bound | Worst tick |
| --- | ---: | ---: | ---: |
| Ten windows across steady gameplay, player/Sarah arrivals, three warm cycles, first-person playback and Cydonia travel | 19,695 | 0.25 | 1.590 |
| Startup through fixture setup | 1,591 | 0.25 | 5.861 |
| Manual-mode travel and vacuum protection | 2,056 | 0.25 | 0.536 |
| Cold Ground Crew equip and subsequent scene | 1,060 | 0.25 | 4.437 |
| In-flight first-person reload and replacement equip | 1,324 | 0.25 | 1.093 |
| Reload during the bound first-person fade, then replacement equip | 1,529 | 0.25 | 1.260 |
| Luna airlock cycle with the player and Sarah inside the trigger | 3,654 | 0.25 | 0.388 |

All ten main windows met their budgets and recorded the expected 18 actor-specific scene starts. The largest remaining frame cost was cold resource loading. Startup included 3.735 ms in ground-geometry loading. The Ground Crew case included 1.638 ms loading ground geometry and 2.124 ms preparing and submitting the fit. Its worker took 67.529 ms. Separate native runs on the same asset measured 65.0 ms p95 for the worker and 0.506 ms p95 for preparation with the source bytes in memory. The frame thread continues during the worker calculation. Per-zone maxima can come from different calls.

The airlock fixture independently checked the vanilla trigger and doors. Sarah started sealing 2.157 seconds after the player. Both finished sealing with the outer door open and removed their helmets on the inward return. The 56 native chamber polls peaked at 0.057 ms. Separate cases passed with the player outside the trigger, Sarah behind the chamber, and Sarah told to wait. [Airlock cases and evidence](../AIRLOCK_CYCLES.md#validation)

The reusable extracted-asset bench reproduced all three fit outcomes over 21 repeated runs each. Ground Crew took 0.474 ms p95 for preparation and 67.297 ms p95 for geometric computation. The installed Praetor helmet resolved through exact fitting in 0.371 ms p95. A valid unskinned counterpart returned no match. Missing resources and paths outside the supplied data directory failed the run.

## Reproduction and limits

The [offline runner](../../tools/Test-SuitProtocol.ps1) checks the optimized DLL, 112 core tests, 57 grip presets, nine shipped corrections, 38 Python tests, the PowerShell harness suite and 15 timed workloads. The core and grip suites also passed under MSVC AddressSanitizer. Lowering the exact-fit limit to 0.001 µs made the native benchmark return exit code 1 and identify the over-budget workload. The [budget file](../../test/performance-budgets.json) records separate steady, transition, startup and worker limits. A live phase must have sufficient frames, actual scene evidence and its required timing zones. The [game guide](../../test/game/README.md#performance) explains how to profile additional scenarios. The [extracted helmet benchmark](../../test/README.md#profile-an-extracted-helmet) measures first-use and repeated fitting costs for other assets.

Raw local reports are under `build/review-20261208/`. The two live evidence directories under `build/companion-acceptance/artifacts/` are `20261208-180353-078-SuitCompanion` and `20261208-181107-041-SuitCompanion`. The first fixture started with the working tree containing the runtime fixes before the commit was created. Both fixtures verified the loaded DLL hash and closed normally. The Default MO2 profile and installed plugin hashes matched their preflight values after cleanup.

The measurements cover plugin CPU work on this machine. The startup window starts at the runtime's first frame. Grip-library compilation during SFSE data load and pose application in the animation callback have separate offline workloads. Whole-game frame time, GPU/rendered appearance, arbitrary modded assets and other engine versions remain unqualified. The cockpit and recovery scripts that depend on retired fault-injection hooks also need requalification. One save load produced two reconciliation calls in the same millisecond. They took 0.033 ms combined and restored the correct state. Those signals can arrive separately on other loads.
