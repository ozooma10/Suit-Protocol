# Companion events and idle helmet checks

On December 2, 2026, the production build at `e092305` used 57–59% less
game-thread time per Suit Protocol tick in three idle scenarios than
`2bd41b5`. The two animation scenarios improved by 9–11%. These measurements
cover this plugin's work during its game-thread tick. Asynchronous Papyrus
execution and the rest of Starfield's frame are outside that timer.

## Measurements

Both runs used Starfield 1.16.244, the same private save fixture, mod list and
game settings. Idle windows started at the same coordinates. Each build ran
eight windows at around 120 serviced ticks per second. The animation workloads
completed eight scene starts and 20 verified appearance cues per build. Means below are total plugin time
divided by completed ticks.

| Workload | Windows per build | Before, µs/tick | After, µs/tick | Reduction |
| --- | ---: | ---: | ---: | ---: |
| Cydonia, player idle | 2 | 45.81 | 18.68 | 59.2% |
| QASmoke, player idle | 2 | 26.01 | 11.26 | 56.7% |
| QASmoke, player helmet cycle | 2 | 30.51 | 27.60 | 9.5% |
| QASmoke, player and companion idle | 1 | 38.51 | 15.95 | 58.6% |
| QASmoke, player and companion helmet cycle | 1 | 47.49 | 42.09 | 11.4% |

Over 13,494 baseline ticks and 13,937 candidate ticks, the highest measured
window tick cost was 0.745 ms and 0.695 ms respectively. The candidate also
recorded a 4.080 ms startup tick before the comparison windows. The single
two-actor cycle per build limits the precision of its timing estimate.

With helmets open and settled, the candidate evaluated the full helmet policy
18.2 times per second for the player alone and 36.2 times per second for two
actors combined. The previous implementation evaluated it each serviced tick
for each loaded participant. The candidate recorded 58 native roster reads
across the timing windows, averaging 0.50 per second. These windows had no
roster-change notifications. Baseline builds predate the new sampling counters.

Door nomination, distance checks and the door scan schedule use the same code
in both builds. The two Cydonia windows recorded 25 stationary scans on the
baseline and 24 on the candidate, consistent with the one-second refresh.

## Gameplay checks

The game delivered a follower notification when Sarah was told to wait, again
when she was told to resume, and on dismissal. The private save/load restored
her automatic binding and renewed the subscription. Wait and resume then
passed again. Replacing Sarah with Andreja released Sarah before binding
Andreja, and dismissing Andreja cleared the binding. Each action produced at
least one accepted notification. Independent vanilla observations showed the
fixture could clear Sarah's active role during startup, so the recorded run
verified stable membership before issuing the first wait command.

At Cydonia a directed approach started the seal animation. The player retained
the seal on exiting into exposure and removed the helmet on returning indoors.
On Luna the player spent ten seconds stationary and sealed, then moved into
vanilla trigger `00175DF9` in the same exterior cell (`002327FA`). Both doors
kept their starting states. Vanilla set the inside keyword, the sampled helmet
policy became breathable, and the player completed automatic removal. This
checked convergence. The exact detection latency was unmeasured.

## Local evidence

The per-window timings, hashes, configuration checks, scene counts and native
sampling counters are in `build/profile-review-dec02/follower-event-comparison.json`.
The private run directories under `build/profile-review-dec02/follower-event-fixture/artifacts/`
are `20261203-032220-861-SuitCompanion` for the baseline and
`20261203-032840-044-SuitCompanion` for the candidate. The executable module
hashes are `F23BDB7B6DA5FF4C3E962F01BFD273C8189F5D29B79AC5FA4A7DD203B00A7994`
and `B97B3891836B683D5D329F8880460A9930A5B7BA1BB1268B7429825307230682`.
