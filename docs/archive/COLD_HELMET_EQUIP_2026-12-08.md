# Cold helmet equip, December 8, 2026

All six cold equips on the final DLL stayed below the 4 ms ceiling and completed a fitted scene. The highest tick on the modded Kellic helmet across its three runs fell from 8.690 ms to 0.758 ms. The highest tick across either helmet was 0.805 ms, and the highest synchronous scene callback was 0.168 ms.

| Cold case | Fresh runs per DLL | Worst tick before | Worst tick after | Median equip-to-fit before | Median equip-to-fit after |
| --- | ---: | ---: | ---: | ---: | ---: |
| Kellic, scene requested after fitting | 2 | 8.547 ms | 0.758 ms | 8 ms | 157 ms |
| Kellic, scene requested at inventory equip | 1 | 8.690 ms | 0.721 ms | 8 ms | 157 ms |
| Ground Crew, scene requested after fitting | 3 | 4.132 ms | 0.805 ms | 73 ms | 165 ms |

## What the bench measures

The 4 ms target applies to the worst Suit Protocol tick and the worst synchronous scene callback during first equip. Each window begins just before the inventory equip and ends after OSF Animation reports completion of the fitted player scene. The bench also measures wall-clock time from the equipment-change event to publication of the fit. It verifies the actor, helmet material, model pair, fit type and animation handle.

Each comparison used the same copied save, third-person camera, installed assets and disposable MO2 profile configuration. Both helmets came from inventory and each was new to Suit Protocol in that game process. Windows managed the filesystem cache across launches. GPU frame time and visual alignment require separate capture.

The Kellic Bounty Hunter Veteran Helmet has 82,109 decoded vertices across its ground and worn models. Its rigid helmet pair matches exactly at 41,007 vertices. Ground Crew has 34,618 vertices across both models and uses the geometric solver. The candidate uses the same fit types as the baseline.

In the immediate-request case, one Papyrus invocation equipped Kellic and requested a seal. On the baseline, the inventory event arrived at 13:58:23.171, the synchronous fit completed at .179, the animation request arrived at .181 and the scene started at .187. On the candidate, the inventory event arrived at 14:08:19.185, the request arrived at .191, and the fit publication and scene start followed in that order at .342. The user-facing tradeoff in this case was **6 ms to 151 ms from request to scene start**. The resulting scene used the exact fit and completed on both builds.

## Where the time went

In the first Kellic baseline, ground geometry took 3.525 ms and runtime fit preparation and solving took 4.730 ms in the same 8.547 ms tick. On the corresponding candidate run, the 16 resource calls totaled 6.101 ms. The longest call took 0.706 ms. Across 20 polls, the entire fit-polling zone, including those reads, totaled 6.260 ms. The worker spent 2.667 ms computing the exact fit and its grip profile, excluding waits for resource bytes. The 157 ms from inventory equip to publication also includes queueing, a preliminary ground profile and frame-to-frame delivery.

Resource streams stay on the game thread. The reader checks its 0.45 ms time allowance between 128 KiB reads and yields after at most 512 KiB per tick. A single engine archive open or read can take longer. The worker decodes the ground and worn models, computes their fit and measures the grip from owned bytes. In breathable air an animated transition can wait up to 750 ms for its first placement. Instant changes, automatic seals and transfers of an already-held helmet bypass that wait.

An unrelated equipment change preserves the placement already visible during a scene or handoff. When the profile cache fills, an actor rechecks its grip measurements while retaining the fit selected for its helmet. An allocation failure during result publication retires the completed request so the next fit can proceed. The release and AddressSanitizer suites cover these cases.

## Standard gameplay bench

| Ten gameplay windows | Baseline | Candidate |
| --- | ---: | ---: |
| Plugin ticks | 20,179 | 19,794 |
| Expected player and companion scene starts | 18 | 18 |
| Mean tick across all windows | 0.0336 ms | 0.0332 ms |
| Highest per-window p99 upper bound | 0.5 ms | 0.5 ms |
| Worst tick, during Cydonia arrival | 1.266 ms | 2.251 ms |
| Ticks at or above 4 ms | 0 | 0 |

Both builds passed all ten windows, including three warm equip/removal cycles, the first-person cycle and Cydonia travel. The separate startup capture peaked at 4.146 ms across 5,336 baseline ticks and 1.620 ms across 815 candidate ticks. The startup window ends when fixture setup completes, so its sample count varies by launch.

## Reproduction

The live bench guide covers enabling the installed helmet in the private fixture, running each variant in fresh processes and comparing the JSON. The offline runner measures worker computation and the slowest frame-side resource delivery per fit separately. The resource delivery target for the memory-backed fixture is 1 ms at p95. [Live bench guide](../../test/game/README.md#cold-first-equip) · [Offline budgets](../../test/README.md#performance-budgets)

The runtime DLL hashes for the paired live tests were `4DD5EB155B99FB74B9095F65FE9ECD629B106A607B0548DB619582A10F59D04F` (baseline) and `4F94CF667B30324E6D0DD7BFDEDEA21A44296F80C5638401807B5A9889B091DB` (candidate, runtime source `697275a`). The seed SHA-256 was `CC2A27B241897E008A5D0A428BA3235B8F5FEBEBDCDCBE357A203F4F37B2B33F`. The installed Kellic archive and plugin hashes are pinned in each Kellic scenario report.

Local artifacts under `build/cold-equip-review/` include `comparison.json` for all twelve cold windows, `gameplay-comparison.json` for the full paired benchmark, `kellic-asset-identity.json` for the decoded models, `final-publish-native/verification.json` for the sanitizer and recovery tests, and `offline/verification.json` for the standard release checks. Each cold comparison row links to its original private fixture report. The paired DLLs are preserved in `baseline/` and `final/`.
