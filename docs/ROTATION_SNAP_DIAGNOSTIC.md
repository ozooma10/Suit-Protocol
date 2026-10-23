# Rotation snap diagnostic — 2026-10-22

Status: continuity fix merged, Suit Protocol migrated to Animation 2.0, and
verified production payloads deployed locally. Starfield launched for the user's
manual test on 2026-10-23 at 02:09 EDT. The user subsequently confirmed: "The snap
is gone now." The reported rotation-snap reproduction has passed manual acceptance.

## Migration, deployment and manual launch — 2026-10-23

Suit Protocol now uses the current public scene API 2.0 and engine services API
4.0 headers, requires Animation 2.0.0, and uses the renamed start-option fields.
All 15 helmet routes retain their entry IDs, clips and frame-timed lanes in
schema 2: 49 global nodes connected by automatic end edges. The authoring
helpers and shipped-content tests follow those edges. The old/new semantic
route comparison preserved every timed segment. Existing motion variants and
other unrelated dirty work were retained; all 25 untouched baseline files
matched their pre-migration hashes.

The production Suit Protocol DLL built with test hooks and automatic installation
disabled. All **163 core tests** and **5 Python motion tests** passed; the
variation generator verified all 49 nodes. The merged Animation build had already
passed all **16 native suites** and was not rebuilt or fully qualified again.

After the camera chat explicitly released the slot, a separate `dev` merge was
found in progress in the shared Animation checkout. That merge was left intact.
Deployment used the retained, tested `6adc8fc` engine/browser DLLs and matching
assets from that revision; one engine settings schema was corrected in private
staging to avoid mixing in the concurrent merge. Browser generated assets matched
their retained build receipt, and all 58 Papyrus native signatures had verified.

The [deployment receipt](../build/rotation-snap-20261022/suit-v2-migration/deployment/deployment-receipt.json)
records 86 hash-verified files across the ordinary Animation, Animation Browser
and Suit Protocol mods, with backups for every replaced file. Existing helmet
profiles and unrelated files were preserved. The helper acquired `runner.lock`
and checked the actual host process list before installation. No profiling or
Animation smoke override was enabled.

Fresh startup proved these exact loaded modules:

| Module | SHA-256 |
|---|---|
| Animation 2.0.0.0 | `48F1CE0F4A34D874E9F29F5872E8B9C51822C19E80E790351EAF885624618AE6` |
| Animation Browser 2.0.0.0 | `2A27976A83B790C0C4CFBFE1EC554C8510D10AD81442BFE3AE815F089E006FA0` |
| Migrated Suit Protocol 0.2.0.0 | `FF9739E07057810F3F716A9F894A4D07C8A1E8910A70AA67725A951BDFFD6F6A` |

The registry loaded 991 nodes, matching all 38 staged schema-2 content files,
including Suit Protocol's 49 nodes. Suit Protocol connected to ABI `0x20000`,
registered synchronous scene events, loaded the fixture and attached the helmet
proxy during gameplay. Browser connected to UI API 2.0. Five unrelated old preview
packs were preserved and skipped as schema 1: hunter-walter, survivor-victim,
the-key, mq101-preview and lin-removal-preview. No Suit Protocol import problem
was reported. Their separate migration is outside this change.

The existing `Suit Companion 20261022-221819-195-SuitCompanion` profile launched
through MO2/SFSE. Game PID **17404** started at **2026-10-23T06:09:34.3123418Z**;
owned MO2 PID **43080** started at **06:09:32.6609484Z**. Hidden helper PID **10180**
retains the shared runner lease until that game's exit. No game inputs were sent.
Pre/post-install profile preservation passed; Starfield itself subsequently wrote
`StarfieldPrefs.ini`. The task did not edit profile settings or close other sessions.

The [durable completion receipt](../build/rotation-snap-20261022/suit-v2-migration/deployment/completion.json)
and adjacent startup logs prevent automatic deployment or relaunch on later
heartbeat checks. The heartbeat remains disabled (`PAUSED`). The game was left
running for the user, who subsequently confirmed that the snap is gone. This
manual acceptance covers the reported rotation snap; it does not establish a
full Animation 2.0 release qualification.

The compatibility source changes were already committed in `442a4ca` by the
separate working-changes commit, alongside the existing motion-variation work.
That commit and its unrelated changes were preserved. This follow-up records
the deployment evidence and user acceptance without rewriting that history.

## Earlier integration checkpoint — 2026-10-23

The qualification chat explicitly released the shared slot at its elapsed-time
checkpoint. Its selected Q7 production suites passed, but panel reopening and
first-person camera acceptance remain open; Animation 2.0 is not fully qualified.

Fix `c9c30699d70346c8f4964f40b49f2cfae4606839` merged without conflicts into
`osf/paired-animation-placement` as `6adc8fc6f72d8cbc146f1a0607ab1e63e858231a`.
Unrelated Animation instructions/docs and all other Suit Protocol work were
preserved. The merged production build passed with profiling and smoke disabled
and automatic installation disabled. All **16 native suites passed once**.
An existing shadowed-variable warning remains in `SceneLauncherTest.cpp`.

The [build receipt](../build/rotation-snap-20261022/merged-production/build-receipt.json)
retains output hashes, logs and the compatibility blocker. The new engine DLL
SHA-256 is `48F1CE0F4A34D874E9F29F5872E8B9C51822C19E80E790351EAF885624618AE6`.

At this checkpoint, Suit Protocol's headers requested scene API **1.3** and services API **3.0**;
the new engine provides **2.0** and **4.0**, explicitly rejecting older majors.
The installed Suit Protocol content still uses **schema 1**, whereas Animation
2.0 requires schema 2 with global node IDs. Its installed DLL hash is
`9F11A670DE34600A609F59A6DB19F190B5A987EB2B599DED33E79EE067EEAE18`.
Installing the new engine alone would prevent the helmet animation consumer
from working. Suit Protocol must be migrated and verified before deployment.

The old private 1.5 candidate and deployment helpers below are historical
reproduction evidence, not the deployment path for the requested merged build.
No runner lease was acquired because installation was blocked before that step.

## Original diagnostic session

Our Starfield PID 47772 started at 2026-10-22 23:01:10 UTC and exited normally at
23:04:16 UTC. The launch helper released the runner lock. See
[launch.json](../build/rotation-snap-20261022/launch.json). Existing MO2 PID 45724
was not owned or closed by this chat. No game input or world commands were sent.

## Reproduction findings and candidate

The retained [capture and logs](../build/rotation-snap-20261022/reproduction-1)
contain 1,302 complete samples, zero drops, and no sequence gaps. Both head-to-held
and held-to-head were captured, along with the right-arm-only hold.

All 18 large upper-body jumps originate at `c_spine`, weighted at 0.25. In every
case, the live/authored quaternion dot product crosses zero: the orientations
pass through 180 degrees of separation. `Nlerp` selects the shortest rotation arc
anew on each call, so that small change switches interpolation sides. Samples
121–123 show a 2.4-degree incoming spine change becoming a 75.9-degree output jump,
then a return on the next sample. Root rotation stays unchanged. Base capture is
fresh at every candidate; this is not the proposed stale-base/probe-gate failure.

The [candidate patch](../diagnostics/rotation-snap-20261022/continuity-fix.patch)
keeps continuous quaternion representatives for the live and authored endpoints.
It preserves the interpolation arc across the half-turn boundary, without motion
smoothing or changing mask weights, translation, clips, or cache capture. State is
per skeleton joint, protected by the existing graph lock, reset at clip replacement,
and retained across rig-slot rebinds. Incoming-layer and handoff crossfade blends
have separate state. Additive blending is unchanged. A degenerate full relative
revolution at half weight re-seeds the otherwise undefined interpolation.

Validation:

- The [native replay](../diagnostics/rotation-snap-20261022/PoseTraceReplay.cpp)
  reproduced all **10,416 original joint output slots with zero element error**
  before substituting the candidate math. It includes the mask handoff and entry
  blend, not just steady playback.
- With the final candidate, the same trace has **zero** jumps above 8 degrees,
  versus 18 originally. Maximum consecutive upper-body chest rotation falls from
  **77.24 degrees to 4.16 degrees**. See [comparison](../build/rotation-snap-20261022/reproduction-1/findings.json).
  This is an offline replay of captured inputs, not fresh in-game acceptance.
- Captured samples 121–123 are a native regression fixture. Additional cases cross
  180 degrees in both directions at 0.25/0.5/0.75 weights and cover the degenerate
  alternate representation. All **16/16 native suites passed**.
- The private releasedbg DLL build passed. Existing name-shadow warnings appeared
  only in the unchanged `SceneLauncherTest.cpp`. An earlier sandbox build attempt
  could not access XMake's cache; the normal host cache build succeeded.
- An initial candidate based on proximity to the previous output was rejected by
  the full replay because it introduced other discontinuities. The final candidate
  instead tracks endpoint representatives and passes the complete captured replay.

The [candidate receipt](../build/rotation-snap-20261022/candidate-v2/candidate.json)
and DLL/PDB are staged under `build/rotation-snap-20261022/candidate-v2`:

- DLL SHA-256: `5BEFEF461926F398E7A24B70810AF1B691EBDBDF31A7EE37A498AB7C575B05D7`
- PDB SHA-256: `DE553C27FDF5171B93943FFD6450F249880A2DDFEFE163935A33FC58981E79BC`
- Diagnostic marker: `rotation-snap-20261022-v2-continuity`.

Historical private-candidate helper:
[Deploy-Continuity.ps1](../diagnostics/rotation-snap-20261022/Deploy-Continuity.ps1).
Do not run this for the merged Animation 2.0 deployment. It targets the older
private 1.5 candidate. It requires Starfield closed, holds the shared runner lock, checks the current
diagnostic and candidate hashes, backs up v1, and updates only the DLL/PDB and
deployment receipt. The original Restore action will still restore the original
pre-diagnostic pair. A fresh user reproduction is the remaining acceptance gate.

The runtime fix and regression fixture are committed in OSF Animation as
`c9c30699d70346c8f4964f40b49f2cfae4606839` on `osf/spine-blend-continuity`, based on
`c5dfa43db8c7ce2d5bad2abf9379ed98da440cd6`. This separate worktree leaves the live
qualification checkout and its HEAD unchanged. The commit contains five runtime
and test files; it does not include the private diagnostic hooks. Its PoseMath
and regression sources match the tested private candidate exactly. The build
and full-suite results above apply to the private 1.5 candidate; the separate 2.0
qualification does not yet include this commit.

Merge or cherry-pick the source commit into the active Animation branch after
qualification is complete. The source worktree is
`build/rotation-snap-20261022/animation-fix-commit`.

Reported trigger: run forward and tap move-left during helmet lifting/removal
at the head. The one-handed hold does not exhibit the snap. The diagnostic
observes the upper-body blend and vanilla-base freshness without changing pose
math, masks, clips, movement, or equipment behavior.

## Installed build

The normal MO2 `OSF Animation` mod contains the diagnostic DLL and matching PDB,
still version **1.5.0.0**. The selected companion-test profile and Default both
enable this mod and disable the profiling override. No competing enabled
Animation DLL or overwrite DLL was found. Profiles were read only.

- Original DLL SHA-256: `482715C3A518E8FCBD890980AD86B7E90FA20515CADD7483FE08D6831D00CCB6`
- Diagnostic DLL SHA-256: `51576F1D3C059A888357CBEB06F6F9E48F48040D712D61B73BE986825773C60D`
- Diagnostic PDB SHA-256: `7BE8E33A0E259E8F1C914F37291206052EB3961DC66596DD7978906A747E1B21`

The DLL/PDB were backed up and copied while Starfield was closed, under the shared
Test Harness `state/runner.lock`. Both deployed hashes match their build outputs.
See [deployment receipt](../build/rotation-snap-20261022/deployment.json).

## Reproduction

Start a fresh Starfield process normally through MO2/SFSE. Run forward and tap
left several times during the hands-at-head portions of removal and equip.
One one-handed hold is useful as a control. No log-level or settings change is
needed. After a visible snap, tell this chat; the writer flushes automatically.

The startup `OSF Animation.log` line contains `POSE DIAGNOSTIC
rotation-snap-20261022-v1 armed`. Files are created under the resolved Documents
folder at `My Games/Starfield/SFSE/Logs/OSF Animation Pose Trace/`:

- `pose-<UTC epoch microseconds>.bin`: fixed-size value snapshots.
- Matching `.json`: schema, capture status, record count, and dropped samples.

The collector records only player partial-body playback, including `rightArm`
as a control. It stops after 16,384 records (55,377,920 binary bytes); a new game
process creates a new trace. There are no keyboard or unrelated application logs.

## Interpretation

Each record is a compose-hook sample, not a guaranteed unique rendered frame.
It records root transform/reference heading; clip, stage, mask, and blend weight;
graph/model/buffer identities; engine/binding/base revisions; the existing probe
result; and the exact branch that refreshed or reused the cached vanilla base.

For root/COM/hips/waist/spine/chest/head joints that exist in the imported rig,
records contain the input slot, previous base, base used, authored pose, and
output slot, plus parent/rig indices, weights, and exact-byte comparison flags.
Input means the buffer before this stamp: it can still contain an earlier OSF
write and must not automatically be called a fresh vanilla pose. Missing joints
remain invalid. Output is after OSF stamping, before the native compose call.

Animation workers only copy values to a bounded queue using a nonblocking lock.
A process-lifetime writer performs file I/O; it never dereferences engine
objects. Contention/overflow increments a dropped counter. The next successful
record also exposes sequence gaps. A sudden matrix delta is a candidate for
comparison with the visible reproduction, not proof of the cause.

Decode with [Analyze-PoseTrace.py](../tools/Analyze-PoseTrace.py). It identifies
large rotation changes, reports base-capture decisions and discontinuities, and
computes chest world rotation only when the entire parent chain is captured:

```powershell
python tools/Analyze-PoseTrace.py '<full path to pose-*.bin>' --output build/rotation-snap-20261022/analysis.json
```

## Source and validation

The current Animation checkout is newer than the installed runtime. To avoid an
unrelated upgrade, the diagnostic uses the retained source manifest associated
with the installed DLL from `OSF Animation/build/profiles/clip-availability-20261022`.
Every retained source hash matched before instrumentation. Supporting files were
exported from `9b3b38fb43d8fa874c675aadb41fea3771d44d7f`, CommonLibSF from
`7b27a43f219f39146d691aab1cbf242be3917564`, and commonlib-shared from
`9fbb74d628134ab4ea3a3cf5c0ed3f7eeabbd01d`.

The private project is [build/rotation-snap-20261022/engine](../build/rotation-snap-20261022/engine).
The reusable [Animation patch](../diagnostics/rotation-snap-20261022/animation.patch)
changes six files: the new trace header/writer, Graph header/implementation,
compose call site, and startup initialization. The current Animation checkout
was not edited. A source-change manifest is retained beside the private project.

Build used releasedbg with profiling/smoke disabled and both XSE deployment
environment variables cleared. XMake needed explicit `-P .` because this project
is nested inside Suit Protocol's build folder. The first configure attempt
selected the parent project and stopped on an invalid option; it built nothing.

- Diagnostic engine compile/link passed with no diagnostic warnings.
- Initial native run: 15/16 suites passed. The registry suite failed because the
  private export omitted `test/smoke`, `test/loop-globals`, and documentation
  example fixtures. The direct run retained that failure too.
- Those matching fixture folders were restored; the unchanged registry binary
  then passed. All 16 native suites therefore have passing results, with the
  initial infrastructure failure retained in the evidence logs.
- Python decoder syntax check passed; its 3,380-byte record size matches the C++
  static assertions. The completed user reproduction and decoded findings are
  recorded above.
- Fresh in-game acceptance of the continuity candidate remains pending.

## Restore

After closing Starfield, run:

```powershell
pwsh -NoProfile -File diagnostics/rotation-snap-20261022/Deploy.ps1 -Action Restore
```

The helper holds the runner lock, refuses if either installed diagnostic file
has changed, verifies the original backups, and restores only the DLL/PDB.
This private diagnostic is not a release or an Animation 2.0 candidate.
