# Implementation status

Updated 2026-10-21 for the 0.2.0 revival. Automatic mode supports player and
one active human companion, fitted helmet models, approach sealing without
aiming, vanilla airlocks, and cockpit Exit Ship. This is locally deployed work,
not a published release. The dated sections below retain earlier milestones;
their test counts, hashes and open items describe those builds.

The current production deployment is the 21:58 EDT recovery build, with test
hooks disabled. All 160 core groups pass. Two private candidate runs completed
54 passing background assertions covering companion cleanup and delayed arrival,
save/load, lifecycle interruptions, walls and pass-bys, cockpit exits, and
breathable/docked hatch travel. Frontier and Razorleaf layouts are covered.
See [current build, evidence and limits](SHIP_EXIT_CHECKS.md#current-deployment-recovery-and-ship-regression-2026-10-21-2158-edt).
Default MO2 currently has Suit Protocol disabled; deployment updated its files.

At 22:29 EDT, the exact installed production DLL also passed 21 lifecycle,
follower/save-load and held-dialogue checks without guarded test hooks. All 17
static captures were reviewed with framing limits recorded. The owned game
closed normally and the private profile/mods were cleaned up. See
[production regression](SHIP_EXIT_CHECKS.md#installed-production-regression-2026-10-21-2229-edt).

At 23:32 EDT, another 11 background assertions had passed: six for companion
cockpit/hatch exits and pre/post-travel reload at The Den, and five for late-ray
activation and withdrawn-scene failure orderings plus real exit/return. The
rare orderings use bounded private fault injection on real reports/callbacks;
their natural frequency is not established. No production fix was needed.
The normal build and all 160 core groups passed again; test hooks are disabled,
the installed payload is unchanged, and Default MO2 is restored.
See [live ordering checks](SHIP_EXIT_CHECKS.md#live-departure-ordering-checks-2026-10-21-2332-edt)
and [The Den](SHIP_EXIT_CHECKS.md#additional-station-the-den-2026-10-21-2328-edt).

Remaining acceptance: natural movement/controller feel, continuous rendered
motion, further hull/station layouts and natural long loads.

The installed production DLL subsequently passed paired equip/removal and
companion-release state checks with sampled motion captures. Reviewed sequences
include the later stow finish; no persistent artifact was visible. Capture
spacing was about 350 ms, so this is not every-frame motion acceptance. See
[sampled production motion](MOTION_CHECKS_2026-10-21.md) for framing limits.

On 2026-10-22, the Narwhal added eight passing background assertions across
breathable cockpit/hatch exits, camera-away approach, pre/post-travel reload,
and delayed companion arrival on an exposed planet. Its surveyed cabin spans
three deck heights. A separate automatic-return timing attempt ended safely
unsealed but used the companion fallback; diagnostic replay showed Sarah
walking through the cabin and entering furniture. A fresh stationary stagger
measurement on this hull remains unqualified. Changes are private fixtures,
runner fixes and evidence only; the installed production payload is unchanged.
See [Narwhal evidence](SHIP_EXIT_CHECKS.md#narwhal-multideck-layout-2026-10-22).

## Cockpit Exit Ship (2026-10-21)

Implemented for Automatic mode with departure anticipation enabled. A fresh
landed-marker exposure check plus the exact Exit Ship event produces an instant
seal during travel; sitting and Get Up do not trigger it. Native background
checks pass idle, Get Up, exposed exit, and return/removal. The native event can
finish travelling before the next verified frame, so no seated or late arrival
animation is attempted. Companion cockpit checks
also pass after fixing a late arrival animation: a following companion from the
same cabin seals on confirmed exposed arrival within five seconds of the event.
Waiting companions remain inside and receive no owned seal. Breathable New
Atlantis and genuinely docked Eye exits also pass for both actors without sealing.
New Atlantis's WGC arrival retained a cabin view despite confirmed native travel,
so that result is native state acceptance only. Subsequent checks also passed
breathable Razorleaf cockpit exit. Physical input, natural long loads and
broader visual acceptance remain open.
See [cockpit behavior and evidence](SHIP_EXIT_CHECKS.md#cockpit-exit-ship-2026-10-21).
Fresh delayed-roster and save/load checks subsequently passed on the 21:58
recovery sources. Production deployment and guarded runtime-test DLL evidence
are recorded separately in that document.

## Landed ship hatch acceptance (2026-10-21)

The current deployed approach implementation also passed five background checks
at the Frontier hatch: idle proximity, lateral pass-by, camera-away approach,
real exit to an exposed exterior, and return/removal inside. No production change
was needed. Follow-up checks passed clear approach, real hatch travel and
pre/post-travel reload at breathable New Atlantis and the docked Eye, including
the Razorleaf's breathable hatch. Natural locomotion and broader locations
remain unverified. See [ship exit evidence](SHIP_EXIT_CHECKS.md).

## Vanilla airlock cycles (2026-10-21)

Implemented and locally deployed. An outward-cycle activation while the player
occupies a supported vanilla chamber starts sealing for a confirmed exposed
exterior. The cycle holds sealing through door motion and releases after
confirmed breathable return. Vanilla's inside-airlock marker plus helmet safety
now correctly identifies sealed pockets in exterior cells on airless planets.

The native build, production Papyrus compilation, and all 144 core groups pass.
Background checks in Luna's real relay airlock passed outward anticipation
before exposure, an outer-open sealed hold, breathable return/removal, and
rejection of nearby activation from outside the chamber. Paired door activation
events have independent tokens; all link reads stay in Papyrus. Companion checks
also passed: independent sealing with a 2.004-second stagger in the chamber,
independent removal on return, no seal while left in the room, and no owned
animation after being told to wait. Natural input, follower pathing, visual
acceptance and other layouts remain open.

Six tested payload files were backed up and deployed at 11:13 EDT under the
runner lock with Starfield stopped; hashes match and unrelated files/original
saves are unchanged. See [airlock behavior and evidence](AIRLOCK_CYCLES.md).

## Obstruction and pass-by filtering (2026-10-21)

**The requested background cases passed.** The root-ray rejection was fixed by
using the door's authored interaction point. A real solid wall blocked an armed
approach; a clear lateral pass-by never armed; approaching with the camera away
started sealing. Removing the wall restored the positive control. Companions
can also obstruct the ray and temporarily revoke intent. All owned games closed
normally. See [the evidence and limits](DEPARTURE_BACKGROUND_CHECKS_2026-10-21.md).

The latest follow-up requires one second of sustained movement toward the
doorway, closing at least one metre and reaching within three metres. The
projected horizontal path must come within 0.75 m of the door origin. Passing
alongside an exit or turning movement sideways cannot retain the approach;
late clearance replies are invalidated. Camera direction remains irrelevant.

The existing Papyrus access query now also requires the player's native
`HasDirectLOS` result to the door, with both references still in the source
cell. An obstructed/failed result provides no destination evidence. This uses
the `C_Head` to `LookAtNode` geometric query, without detection or targeting.

The native build, all 138 core groups, production/fixture Papyrus compilation,
PowerShell syntax, settings JSON and diff checks pass. Tests cover lateral
pass-bys, diagonal approaches, turning with a reply pending, sampling gaps,
stopping, and rejection/revocation of blocked-clearance replies. They do not
alone prove the engine's wall/door collision behavior; the separate Cydonia
background checks now cover that fixture. Natural movement and other layouts
remain pending; a path inside the doorway margin
still counts as an approach, even if the player intends to turn later.

DLL, symbols, rebuilt departure script/source and settings schema were backed
up and deployed at 05:23 EDT under the runner lock with Starfield stopped.
All five installed hashes match and unrelated installed files are unchanged.
Receipt: `build/local-deployment/20261021-092321-departure-clear-approach/deployment.json`.

At 06:21 EDT the exact live-tested departure PEX and matching source were backed
up and deployed under the same lock, with the game stopped. The DLL is unchanged;
unrelated files and original save/cosave hashes match. Current PEX SHA-256:
`11CB50FAA276667D2A8712B8AEC888CB5FB72CECBD9452C0941C6BA0298E406B`.
Receipt: `build/local-deployment/20261021-062157-departure-authored-ray/deployment.json`.
The deployment receipt retains the source changes relative to `85e999a`.

## Earlier departure without targeting (2026-10-21)

The latest local follow-up discovers nearby load doors without reading the
reticle or camera. Closing at least one metre and reaching within three metres
after a one-second nomination can start sealing for a confirmed exposed
destination. Standing still does not trigger it; looking around does not cancel
it. Retreating 1.5 m from the closest point withdraws intent and requires a fresh
approach and destination reply. The two-second companion stagger and animated
settle remain in place.

The releasedbg DLL builds and all 133 core test groups pass. Revised background
runners cover movement without targeting, camera independence, and retreat;
PowerShell syntax, settings JSON and the Papyrus fixture helper compile pass.
Those runners have not been run live. Natural walking, nearby walls, corridor
pass-bys and adjacent exits still need gameplay acceptance.

The DLL, symbols and settings schema were backed up and deployed at 05:01 EDT
under the shared runner lock with Starfield stopped. Installed hashes match,
and unrelated installed files were verified unchanged. Receipt:
`build/local-deployment/20261021-090102-departure-no-targeting/deployment.json`.
This is an uncommitted follow-up to `85e999a`; the receipt retains the source
diff and hashes. The earlier reticle-based evidence below does not qualify it.

## Manual-test fixes (2026-10-21)

The user confirmed normal arrival removal, visible sealing before departure,
and normal removal after a completed seal. Looking away during sealing revealed
a snap to the hip. Commit `9e0a053` preserves the active sealing scene on aim loss,
then lets current indoor policy animate removal; that DLL is locally deployed.

Commit `8619319` adds a two-second companion delay for matching automatic
helmet motions in breathable air, covering both removal and anticipatory sealing.
Actual exposure bypasses the delay. All 124 core test groups and the native build
pass. The background runners now cover the longer gap and cancellation both
before and after Sarah starts. The stagger DLL and symbols were deployed at
03:53 EDT with Starfield stopped, under the shared runner lock; source and
installed hashes match. Fresh live/visual checks remain pending. See
[departure sealing](DEPARTURE_SEALING.md) for exact evidence and limitations.

## Earlier anticipatory sealing validation (2026-10-21)

Automatic mode now checks nearby load doors under the player's reticle and
begins sealing the player and active companion for a confirmed exposed exterior.
The bounded intent is cancelled on aim loss, changed cells, loading, mode changes
or expired evidence. Each actor retains its own scene and interruption policy.
Unknown destinations do not trigger anticipation, and travel is never blocked.

The native build and regenerated scripts pass, with 117 core test groups.
The built and locally deployed DLL SHA-256 is
`3DC85F27EB857EA06A2F72CE7785B124D8AF06075609D24CDE16F815A3E4C23E`.
Fresh background acceptance passes all 29 groups: eight departure checks and
all 21 dialogue/lifecycle/follower regressions. A third-person capture shows
both worn helmets indoors before activation. The owned game exited normally
with code zero and its temporary profile was removed. Natural input, ship
hatches, continuous motion and audio remain separate acceptance. See
[departure sealing](DEPARTURE_SEALING.md) for exact build and session evidence.

## Local rebuild and companion prototype (2026-10-20)

The [held-dialogue follow-up](COMPANION_DIALOGUE_ACCEPTANCE.md) now keeps an
already-held helmet in hand through conversation and resumes the same scene
afterward for either actor. New motion remains blocked inside dialogue.
The deployed build passes 113 core groups and 21 live groups across dialogue,
unloaded/settings/door lifecycle and follower/save-load regression. Static
captures were reviewed with camera limits recorded; continuous motion remains
separate.

The follow-up now discovers one active human companion in Automatic mode,
releases on waiting/dismissal, observes that actor's own environment, and briefly
staggers shared removals. Manual mode remains unchanged. Current evidence and
limits are recorded in [automatic follower acceptance](COMPANION_AUTOMATIC_ACCEPTANCE.md).
The [lifecycle follow-up](COMPANION_LIFECYCLE_ACCEPTANCE.md) fixes ownership loss
after long loads and re-enrollment after settings cleanup while unloaded. The
deployed build passes eight extended groups plus all nine earlier regressions,
with static capture review and a verified normal exit. Natural follower travel
and continuous animation quality still need broader acceptance.
The paragraphs below describe the earlier explicit-binding milestone.

The moved checkout was rebuilt locally from `1f2dc85` and deployed to MO2 after
the core suite passed. XMake's cached project path and generated headers still
referenced `ARCHIVE`; configuration now uses this checkout and fresh output in
`build/local-20261020`. The complete installed payload was backed up, all 18
payload files verified, and the existing profiles and unrelated files preserved.
Baseline receipt: `build/local-deployment/20261020-190141-baseline-1f2dc85/deployment.json`.

The first companion implementation adds explicit binding and manual requests for
one loaded human with a fitted helmet. It has its own runtime, protocol, hair,
props, scene routing and save ownership. No companion is enrolled automatically.
The DLL and engine-free regression suite pass. The first Sarah/player run found
an indoor worn-helmet failure, retained in [initial acceptance](COMPANION_ACCEPTANCE.md).
The follow-up holds and restores the companion's native suit-show value. Its
[visibility retest](COMPANION_VISIBILITY_ACCEPTANCE.md) passes indoor endpoints,
overlap, independent release, equipment cleanup, motion-save recovery and external
hide handling. The [handoff fix and retest](COMPANION_HELMET_HANDOFF.md) resolves
the worn/held overlap in sampled removal/replacement frames and verifies suit
visibility after load and forced-hide recovery. Broader motion acceptance remains
separate from this Sarah/Constellation fixture.
The historical live results below do not qualify this new refactor.
See [companion implementation](COMPANION_IMPLEMENTATION.md) for commands, lifecycle
boundaries and the next milestones. The departure follow-up above supersedes
this milestone's earlier departure roadmap.

## Female helmet and stowed-prop follow-up (2026-10-20)

The candidate now resolves the actual native sex-dependent worn model before
matching a measured fit. Matching female actors receive fitted scenes and clone
materials. The owned hip clone's exact actor-rig entry is synchronized before
refreshing its world transforms and render state, fixing the stale tiny scale
behind missing stowed props. No body bones or fit geometry changed, and Mark I
stays excluded.

Build, core and Python checks passed; the fix is deployed. Native checks and
visual review covered all 49 female automatic variants, then all 19 female
manual/instant representatives after the rig fix. A costly memory-query guard
was replaced with bounded guarded access. The final binary passed 16 targeted
female/male animated and repeated instant cases with zero runtime errors;
the helper averaged 0.0066–0.0181 ms across the four measured intervals.
The owned game exited and temporary test files were restored. Exact build-by-build
coverage and limits are tracked in [female helmet validation](FEMALE_HELMET_VALIDATION.md).
The sections below retain the earlier builds' results.

## Per-model helmet alignment (2026-10-20)

The local candidate now selects fitted scene variants for 19 exact male model
pairs (49 surveyed armor records) and composes the same correction into inherited
hip/handoff placements. It retains the base clips and cues. DLL build, core
tests, generator checks and real-vertex verification pass; maximum shipped fit
residual is 0.075095 mm. Mark I remains excluded after triangle-distance checks
confirmed a local surface mismatch up to 20.45 mm. All other approximate pairs
and unverified female fits remain outside the new table.

Deployed to local MO2 and tested through the native SFSE harness on Constellation,
Cydonia and UC Pilot. Live testing exposed zero-valued CommonLib slot fields;
selection now matches the unique complete model pair among addons. Fitted
cycles, automatic Cydonia removal, held countermand, equipment interruption and
Mark I exclusion checks passed. That first run found Cydonia's carried/worn
material mismatch; the follow-up below addresses it. See
[deployment evidence and limits](HELMET_MODEL_ALIGNMENT.md#local-deployment-and-live-checks-2026-10-20).
The other live evidence below predates this change.

## Helmet variant and female baseline (2026-10-20)

All 30 additional male armor records passed the native fitted cycle checks,
bringing coverage to all 49 records in the 19 verified model pairs. The female
fixture was confirmed by native `ActorBase.GetSex()`. Its 49 automatic cases
select instant fallback for 48 records and the existing Constellation form
fallback for one. Female model fitting and material restoration remain disabled;
variant color loss is visible in captured props. Female presentation is not
accepted. All 19 female manual representatives also reached idle through legacy
scenes, with no fitted correction or material restoration. Findings are recorded in
[helmet variant validation](HELMET_VARIANT_VALIDATION.md). Mark I stays excluded.

## Helmet clone appearance (2026-10-20)

The follow-up restores the native model and equipped-instance material swaps
omitted by null-requester ground-model cloning. It covers the hip proxy and
scene-owned hand props through same-frame appearance cues, while retaining the
alignment, animation and hair timing. Mark I remains excluded.

The deployed fix builds and passes the C++ core suite and all five Python
fit/scene checks. Native harness captures confirm Cydonia's yellow details now
survive removal, holding, hip stow and equip. One representative armor from each
of all 19 verified male model pairs passed removal/equip cycles, with sampled
head/hip captures reviewed. Held countermand, equipment interruption after prop
creation, Mark I exclusion, automatic removal and same-form re-equip also passed.
The run used a disposable male fixture; all variants, bodies and viewing angles
remain outside this acceptance. Evidence and deployment hashes are recorded in
[helmet appearance validation](HELMET_APPEARANCE.md).

## Hair fade timing refinement (2026-10-20)

The user reports that the deployed fade-only build works and requests a later
fade on equip and an earlier fade-in on removal. The first pass moved equip
F59 -> F62 and removal F67 -> F64, each a 0.10 s shift at 30 fps. The user
liked that result and requested an earlier removal fade again. Both removal
variants now start at F63, immediately after the helmet-off and commit cues at
that frame. Equip stays at F62. Durations remain 0.30 s out and 0.45 s in.
Removal's instant hidden cue remains F62, before the F63 helmet-off handoff;
equip's fade nominally completes at the F71 helmet-on handoff.

For the first tuning pass, all 101 core test
groups pass; a structural comparison confirms only the four cue times changed.
The scene was backed up and deployed with Starfield closed, with its installed
hash verified and all 17 other installed files unchanged. Receipt:
`build/fade-timing-deploy/20261020-115857/deployment.json`. No DLL rebuild was
needed. The F63 follow-up also passes all 101 groups. Its scene comparison
confirms only the two removal fade start times changed from the installed
first pass, retaining helmet-off/commit before fade-in at F63. It was backed
up and deployed with all 17 other files unchanged; receipt:
`build/fade-timing-deploy/20261020-120245/deployment.json`. The user playtested
the final timing, reported that it looks good, and accepted these tweaks.

## Hair fading selected after morph trials (2026-10-20)

The user reports that the morph experiments do not produce the desired look
and prefers hair fading for its appearance and simplicity. The initial source
used only the existing opacity cues: equip F59 over 0.30 s, removal hidden at
F62 and fading in from F67 over 0.45 s. Both variants match. The temporary hood
stays off; normal native helmet visibility still owns the worn endpoint.

Removed the ten compression/relaxation cues, runtime interface and envelope,
five native morph hooks, assembly bridge and hook trampoline allocation.
The existing fade mechanism and restoration behavior are retained. Historical
probe code and results remain available, with probes disabled by default.
The compression runners require the historical build and do not validate the
current runtime.

Validation: the native DLL and test executable build successfully; all **101
core test groups** pass. Shipped-scene replay permits only opacity hair cues,
and the cleanup matrix covers fading through interruptions, failure, completion,
reconciliation, safety seal, countermand, loading and world reset. A structural
comparison confirms the scene document changed only by removing the ten morph
cues.

Commit `92a5da2` was subsequently deployed to the local MO2 Suit Protocol mod,
including the matching scenes, clips, schema and compiled Papyrus API. The
previous installation was backed up and helmet placement settings preserved.
All 17 payload files were verified; the receipt is
`build/fade-only-deploy/deployment.json`. The user reports that it works in game,
with the timing refinement requested above. Earlier live evidence remains below.

## Native hair compression plus fade (2026-10-17, retired)

The historical candidate added Starfield's authored **Hat/HideEar morphs** to
the hair fade below. Equip compresses earlier (F24 to 0.25 over 0.30 s, F33 to
1.0 over 0.25 s). Removal holds full compression from F62, relaxes to 0.25 at
F96 over 0.30 s, and releases at F105 over 0.60 s. Both contact variants match.
The opacity cues remain unchanged: the comparison without them still showed
rear hair crossing the helmet at seating, so compression alone is insufficient.

`HairCompression` publishes an eased amount and the current player's retained
face-data identity from Animation's frame drain. Five verified native recompute
call sites apply the two channels after vanilla, under the existing native lock.
The native equipment weights remain the floor; equipment source bits and other
morph channels are untouched. An assembly bridge preserves the native caller's
internal register contract. Exact 1.16.244 address/call fences disable compression
if the contract differs. The earlier raw-write probes are not enabled in this build.

Replacement face data inherits the current amount. Release stays published until
the native producer acknowledges zero, then relinquishes the retained object.
World reset revokes publication immediately and releases references in the frame
drain without writing retired face data. This implementation is retained in Git
history through commit `8b962df`.

Validation on the final DLL and scene, background commands only, with captures
inspected, in `build/arrival-acceptance/artifacts/20261017-214239-389-SuitProtocolArrival/`:

- Male and female Viking Braids equip/removal: 28-frame bursts in each direction,
  fractional/full producer readback, restored native morphs and clean endpoints.
- Viking Braids to Dreadlocks during compression: distinct live face-data bindings
  and normal restoration. Active interruption released compression and restored it.
- Saved during compression, loaded that save during another active compression,
  then completed a fresh cycle on new face data. Final hair suppression, retained
  visibility bits and hood overrides were zero; no active/pending scene remained.
- Normal `qqq` exit observed. The private DLL/PDB/scene were restored to their
  original hashes. Original scenario failures from an incorrect log label and
  singleton file-list handling remain in the evidence; corrected readback and the
  resumed save/load scenario establish the corresponding passes.
- Native build and all **103 core test groups** pass. Frame-service telemetry over
  47,341 ticks averaged 0.0334 ms with no ticks at least 4 ms; this does **not**
  separately time the native morph hooks or establish an FPS result.

Deployed with Starfield closed to `C:\Modding\Starfield\MO2\mods\Suit Protocol`:
DLL `501B226CDF4013B8466567C2BB1E1A280C51A35B0073CB3823E772DA68CDDD3A`, PDB
`81A5F8377E2B59EF93DD26E48C1F90C7D6ED805082745EFE63AC2AE2A742D1A2`, scene
`482019582D4457E3A274D7434948FB8F966075F376A84F1AEFFAA421B1F8F5E8`.
All 20 other production files retained their hashes. Previous payloads are in
`build/deployment-backups/20261017-175356-pre-hair-compression/`; the receipt is
`build/hair-compression-native/deployment.json` and is copied into the live run.
This was a local candidate, not a published release.

Still open: modded/very long hair, first-person, other helmets, locomotion and
physical controller acceptance. The captured third-person samples do not establish
all-angle clearance. Door/deferral tests below predate this change and were not rerun.

## Hair-only fade local test build (2026-10-17, selected approach)

Scalp hair now dissolves around helmet contact instead of clipping through the
moving shell. The temporary hood stays off. This supersedes the hair-visible
candidate below and the earlier negative material probe in `test/hair-fade-probe/`.

Why the earlier probe failed: material OverallAlpha/AlphaTestRef writes are not
what the renderer's actor fade reads. Each geometry's GPU instance alpha comes
from its *Model* row (the BSFadeNode's renderer Model), and the renderer copies
the geometry-to-Model link into host-side registration only when the geometry's
scene binding changes. Re-keying the Geometry ForeignKeys alone was also
verified to do nothing.

Mechanism (`src/Integration/HairModelFade.*`): allocate one private renderer
Model; set only the matched scalp-hair geometry's ForeignKeys to it; remove and
re-set that geometry's unchanged scene binding in the same frame so the renderer
re-registers it; write the private Model's fade. Restoration re-keys to the
nearest fade-node ancestor's Model, re-registers, and frees the private Model.
No material, mesh, actor Model, or other actor is written. All calls are exact
1.16.244 AddressLib IDs with address and prologue fences, run only from
`HairVisibility::Tick` in Animation's frame drain; callbacks still only enqueue.
Unsupported runtimes log once and leave hair visible.

Scene cues (both variants of each contact clip): equip `hair.fade_out` F59
(0.30 s, invisible before the F71 seat); removal `hair.fade_hidden` F62 (instant,
under the worn helmet) then `hair.fade_in` F67 (0.45 s). Completion,
interruption and reconciliation fade back in; a restore while the helmet is
presented sealed waits up to 1 s for the native helmet to hide the hair and then
restores invisibly. Loading resets immediately and frees the private Model.
Replaced scalp geometry is re-keyed home and the new geometry inherits the fade.

Live evidence (disposable background runs, no input or focus recovery; captures
inspected), under `build/arrival-acceptance/artifacts/`:

| Run | Result |
| --- | --- |
| `20261017-153226-383` | Re-key alone (with/without mirrored bounds/binding): hair stayed opaque. Papyrus SetAlpha control also opaque. |
| `20261017-154331-545` | Re-key plus same-frame re-registration: male Messy Business, female Dreadlocks (mesh + tie), female Viking Braids partially transparent at 0.5, gone at 0, restored; smooth 4 s timed fade out/in; two nearby NPCs kept their hair while the player's was at 0. |
| `20261017-155558-807` | Shipped cues on real removal/equip scenes with Viking Braids (burst contact sheets); mid-fade head-part replacement; save/load during a fade released the private Model and hair rendered normally. |
| `20261017-160733-300` | Deployed build from the regular mod, Dreadlocks removal/equip bursts. |

Deployed with Starfield closed to `C:\Modding\Starfield\MO2\mods\Suit Protocol`:
DLL `2856374381307374D3C7A497F0D16BB9C3D2865C0A2B7BD1517CFB616354D20B`, PDB
`2560D0EBD65DA5F52E612CB2C089BC2EE3EBC88E0CB3FEF73CD1BAB2D26B6762`, scene JSON
`B74E15B33FD64499DFCB0F51C725438B15DAF26322D20F592109F71866764E0D`. Previous
files are in `build/deployment-backups/20261017-120316-pre-hair-fade/`. Core tests pass.

Not validated: modded hair meshes, first-person, NPC helmet scenes (only the
player is targeted), other helmets, and very long modded hair. During removal the
fade-in completes while the shell still rests on the crown (about frames 10-19 of
the burst); the hair reads as tucked under the rim rather than clipping through
it, but the F67/0.45 s timing is a tuning knob. The door/deferral runs below
predate this change and were not rerun.

## Hair-visible playtest candidate (2026-10-17)

The user reports that the manual motion largely looks right, but the temporary
hood appearance is jarring, and selected leaving hair visible for the next
comparison. Both removal and both equip scenes now omit hair.hide and
hair.release. This disables the temporary hair suppression and hood reveal;
Starfield still owns normal hair/hood visibility when the worn helmet hides or
returns at F63/F71. All AFs, prop/action/sound timing, and native code are unchanged.
The existing cue cleanup implementation is retained for a possible later short
hair-only window. Fresh visual acceptance of hair crossing the shell is pending.

The core test executable was rebuilt and all 100 groups pass, including cue
replay checking that neither direction arms hair suppression and that the native
head swaps remain F63/F71. The scene JSON was deployed with Starfield closed;
its SHA-256 is `1177255ED3F517ECD33BF9079AEE8922FD1313113053D4DEFB538DA367F3F6C7`.
All 22 other production files match their pre-change hashes. Source/installed
scene backups, the test log, and deployment receipt are in `build/hair-visible-trial/`.
The door/deferral runs below predate this scene change and were not rerun for it.

## Default door-return fix (2026-10-17)

The default **five-second** Cydonia turn-back now passes. The old cell remains
breathable during the roughly ten-second departure, before `FaderMenu` opens.
A player activation of an unlocked teleport door now holds an already pending
automatic removal until the cell changes. Screen fades also suspend automatic
motion and its timeout. Returning outside cancels removal with the helmet still
on; normal weapon deferrals retain the five-second default. Abandoned door
activations are bounded to 30 seconds before the ordinary wait resumes.

The native DLL builds and all **100 core test groups** pass. Two timeout
regressions failed against the original core before the fix; coverage now also
includes Instant style, arrival cancellation, repeated activation, expiry,
world-reset cleanup, and restarting the normal timeout after transit.

Fresh background run `20261017-061344-827-SuitProtocolArrival` passed **9/9**
actual-door assertions at the unchanged default: natural armed arrival, held
removal throughout departure, sealed return with zero instant fallbacks, no
late scene after holstering or waiting past the timeout, and normal animated
removal on re-entry. The native departure lasted 10.007 seconds; command through
endpoint observation lasted 11.904 seconds. Inspected captures show the helmet
worn outside and the bare head inside. This closes the default-wait behavioral
gap; continuous motion quality remains a separate visual gate.

The same deployed build then passed all **14/14** existing deferral/override
checks in fresh run `20261017-061613-932-SuitProtocolArrival`: weapon hold/recovery,
the normal five-second instant timeout, no late scene, competing-scene recovery,
manual countermand/override, area reset, and unfitted-helmet fallback. Three
captures were inspected; final hair suppression, retained visibility bits, and
hood overrides were zero. Both owned test games are closed, the private helper
is removed, and private Settings values are unchanged. Final DLL/PDB hashes
match the tested build; all **21 other production files** are unchanged.
Receipt: `build/door-return-fix/verification.json`. Tests used background console
commands; physical input and continuous motion acceptance remain separate.

The tested DLL/PDB were deployed with Starfield closed. Current DLL SHA-256:
`82DDDFDE14BE8D1F6CF112FBFA5C4303A23FCB93A8A277C2F696284BF33D0E5B`.
Evidence under `build/arrival-acceptance/artifacts/20261017-061344-827-SuitProtocolArrival/`
includes results, transit timing, captures, logs, source snapshot, build/helper
manifests, and the deployment receipt. `build/door-return-fix/` retains build and
regression logs plus the original working-file snapshot. Earlier run
`20261017-060530-870` retains a scenario timing failure (sampled during arrival
fade); `20261017-060755-140` retains the rejected fade-only candidate, which
missed the pre-fade departure interval. Both use the `-SuitProtocolArrival` suffix.

## Actual door reversal acceptance before the fix (2026-10-17)

Historical results below; the default-setting gap is closed by the fix above.

Pending-removal cancellation passed through Cydonia's actual doors with a
**20-second wait configured only in the private test profile**. Eight background
assertions passed: initial indoor state, natural exterior equip, drawn weapon
outside, natural armed arrival deferral, pending cancellation on return outside,
sealed state after holstering, no stale removal after the timeout, and normal
animated removal on re-entry. All endpoints have no active/pending scene and
the complete run has zero instant fallbacks.

The default **five-second** case did not meet the intended no-swap reversal
expectation. The return command was dispatched promptly, but the door transition
took longer than the wait. The captured runtime sequence was:

| Default-wait event | EDT time |
| --- | --- |
| Interior policy requests removal; `WEAPON_DRAWN` defers it | 00:44:26.956 |
| Return door handler completes | 00:44:28.068 |
| Removal timeout uses instant unseal, still indoors | 00:44:31.962 |
| Exterior becomes current; seal now waits on the drawn weapon | 00:44:37.584 |
| Exterior timeout uses instant seal | 00:44:42.587 |

Thus the exterior was cosmetically unsealed for about five seconds before
recovering. The helmet remains mechanically equipped throughout. This matches
the current bounded-wait behavior, including deferrable exterior sealing, but
does not satisfy the checklist's stronger no-cosmetic-unseal expectation for
this immediate return route. That default-setting item remains open; the
longer-wait pass must not be presented as closing it. No production behavior or
default was changed during this acceptance slice.

With the private 20-second wait, removal became pending at 00:48:43.080 and the
return door handler completed at 00:48:44.230. At 00:48:54.006 the exposed-side
policy cancelled the still-pending removal. Holstering and an additional
21-second wait left the helmet sealed with no pending scene or fallback.
Re-entry then completed animated removal at 00:49:37.902. Inspected captures
show the worn helmet outside and a bare head inside; the final diagnostics
confirm a stowed proxy and zero retained hair/hood overrides. Still frames do
not establish continuous motion quality.

Evidence under `build/arrival-acceptance/artifacts/`:

- `20261017-044102-947-SuitProtocolArrival/`: retained default-wait failure,
  `door-reversal-results.json`, `timing-analysis.json`, commands and fresh logs.
- `20261017-044650-456-SuitProtocolArrival/`: conditional eight-assertion pass,
  `door-reversal-results.json`, `visual-and-timing-review.json`, two inspected
  captures, settings/build manifests, source snapshot, and cleanup receipt.

The reproducible scenario is `test/game/Run-DoorReversal.ps1`; its timeout
parameter verifies the loaded setting instead of changing it. Setup uses the
disposable QASmoke seed and enables hiding once; subsequent policy changes come
only from activating doors `002B3BC7` and `002DC7E0`. No keyboard, mouse, focus,
or synthetic policy reversal was used. The private values file was restored
byte-for-byte, the test helper removed, and both owned games/launchers exited.

The production DLL remains the prior verified build, SHA-256
`A3F87840A1794B4ACDBC0AF2CA0A5F7E41C98C25C8CC058EF25A8FDD3B65B6CA`.
Only scenario/documentation files changed, so native build/core tests were not
rerun. PowerShell parsing, diff checks, and deployed hash verification pass.
Walking/sprinting, ship ramps, continuous visual acceptance, and graceful quit
remain separate gates.

## Deferral and override acceptance (2026-10-17)

The baseline run found that a drawn Eon held at rest did not defer helmet motion:
`weaponAlertDrawn` is an AI alert flag, not the native drawn-weapon state. The
capture shows the pistol in hand while diagnostics incorrectly report available.
The fix uses `(actorState2 & 7) >= 3`, verified against the installed 1.16.244
Papyrus `IsWeaponDrawn` callback at RVA `0x1FD1490`; the separate aiming blocker
remains. Baseline failure evidence is retained under
`build/arrival-acceptance/artifacts/20261017-035521-387-SuitProtocolArrival/`.

The corrected native DLL builds, all 97 existing core groups pass, and the
installed MO2 DLL matches SHA-256
`A3F87840A1794B4ACDBC0AF2CA0A5F7E41C98C25C8CC058EF25A8FDD3B65B6CA`.
The fresh background run passed all 14 scoped assertions from 00:08 to 00:10 EDT:

| Check | Fresh result |
| --- | --- |
| Drawn Eon | `WEAPON_DRAWN`, pending removal, no active scene; capture shows the helmet still worn. Holstering resumes animated removal with zero fallbacks. |
| Weapon timeout | Exactly one instant swap after 5.008 s; holstering afterward starts no late scene. |
| Competing OSF scene | `EXTERNAL_SCENE` holds equip; ending the scene resumes equip and reaches sealed with no extra fallback. |
| Manual countermand | Toggle after the head-removal cue reseals; the manual seal persists against unchanged indoor policy. |
| Area reset | Moving from QASmoke to Cydonia clears the override and completes removal; capture shows the helmet on the hip. |
| Unfitted UC pilot helmet | Both directions use `NO_FITTED_PROFILE` instant fallback; final total is three, including the weapon timeout. Endpoints have no active/pending scene. |
| Final ownership | Hair suppression is false, retained hair bits and hood overrides are zero; final capture shows the UC pilot helmet on the hip. |

Evidence is under
`build/arrival-acceptance/artifacts/20261017-040715-144-SuitProtocolArrival/`:
`deferral-results.json`, timestamped observations, `visual-and-log-review.json`,
fresh logs, payload/build/helper manifests, three inspected captures, and cleanup
receipt. Reproducible test sources and instructions are in `test/game/`.
The test helper was staged only in the private output mod and removed after the
owned game and launcher exited. The corrected production DLL remains deployed.
Stopping used the harness and does not establish graceful in-game quit.

All input was through the background console mailbox, with no keyboard, mouse,
or focus commands. Weapon and scene tests changed the hiding preference in a
stationary fixture; they do not establish natural arrival while armed, physical
hotkey dispatch, walking/sprinting, ship ramps, dialogue/combat/furniture/jetpack,
all countermand phases, or continuous visual quality. Those gates remain open.

The earlier corrected-build run `20261017-040139-281` passed weapon deferral and
holster recovery but failed an invalid reversal assertion: it wrote zero to
B120B while Suit already owned zero to hold the helmet on. This caused no actual
policy change, so the pending removal correctly reached its timeout. The original
failure and `deferral-test-amendment.json` remain preserved; no natural door
reversal acceptance is claimed. The final run omits that invalid stimulus.

Test isolation also needed repair: Steam restored an extra save into the reused
private folder, and the fixture gate rejected the wrong load in run
`20261017-035226-433`. Each Start now uses an owned per-run save directory, matching
the canonical harness. Startup log-rotation aborts in `OSFTestHarness.dll` remain
an infrastructure issue; blocked runs `035203-511`, `035501-140`, `040118-673`, and
`040649-047` (all prefixed `20261017-` under the same artifact root) retain evidence.
The successful retry required no further production code change.

## Arrival acceptance follow-up (2026-10-16)

The background Cydonia door round trip found a real failure in the earlier DLL:
an exterior equip set B120B to zero, and returning to the pressurized interior
never requested removal. B120B is the inventory hiding preference, not vanilla's
per-area visibility decision. The exterior capture also showed the worn helmet
before the protocol's equip cue. Baseline evidence is under
`build/arrival-acceptance/artifacts/20261017-001114-732-SuitProtocolArrival/`;
`acceptance-amendment.json` corrects its original shutdown-only "passed" receipt.

The fix samples vanilla's sealed/atmosphere/hazard conditions independently of
temporary presentation values, preserves the hiding preference, and uses an owned
force-hide only when native hiding cannot hold the requested cosmetic state.
Per-save ownership uses the existing OSF Persistence API; callbacks do no engine
work. Returning through a door while deferred cancels the stale automatic request.
The DLL builds and all 97 core test groups pass.

The first candidate was rejected in-game because CommonLib's partial condition
node/context layouts differ from 1.16.244. Its evidence is retained under
`build/arrival-acceptance/artifacts/20261017-011825-933-SuitProtocolArrival/`.
The corrected DLL, SHA-256
`43AC9EBFE4CEBE6C8D3A1E78A9F59A97785F1090DD4D7C33928E8504B84245EB`,
passed the background subset on Starfield 1.16.244 from 21:36 to 21:41 EDT.
This was the build used for that run; the current deployment is recorded above.
Evidence, fresh logs, payload hashes, screenshots,
and `acceptance-results.json` are under
`build/arrival-acceptance/artifacts/20261017-013603-900-SuitProtocolArrival/`.

| Check | Fresh result |
| --- | --- |
| Native condition layout | Verified on initialization; Cydonia resolves breathable and Mars exterior resolves exposed. |
| Actual Cydonia door exit, twice | Full equip scenes complete; sealed endpoints have no active/pending scene, preference 1, force-hide 0. |
| Actual Cydonia door entry, twice | Full removal scenes complete; unsealed endpoints have a visible stow proxy, no active/pending scene, preference 1, force-hide 0. |
| Exterior state before equip cue | At 21:39:51, policy is sealed while presentation remains unsealed using owned force-hide; capture shows the helmet in hand with no worn duplicate. |
| Saved cosmetic ownership | Manual seal indoors saves preference 0 with `SUIT/HELM` version 1, ownership bits `0x3`. Loading during a removal restores that record, recovers preference 1, and completes Automatic removal without retained hair/hood suppression. |
| Policy churn | No instant fallbacks; each natural exit has zero reassertions and each entry has one. |

The manual indoor seal also stayed sealed against the unchanged native unsealed
policy before saving. The save/load check exercised interruption of an active
removal, not saving within a hair cue or between individual actor-value writes;
the latter is covered only by core tests. The mixed idle/transition profiler
window averaged 0.0433 ms across 21,513 Suit Protocol ticks, with a 4.056 ms worst
tick during the first cold scene start. This is not whole-game frame time.

Testing used the background console mailbox and WGC captures, with no keyboard,
mouse, or focus commands. The player stayed stationary after each door load.
Ship-ramp walking, sprint deferral, a live turn-back during deferral, continuous
flicker/motion inspection, and the remaining deferral/override checklist cases
remain open. The harness stopped the disposable game; this does not prove a
graceful quit. The owned launcher exited too, releasing the shared test slot.

One preceding launch aborted in the harness's log rotation before Suit Protocol
loaded. It is recorded as blocked under
`build/arrival-acceptance/artifacts/20261017-013518-058-SuitProtocolArrival/`;
the retry succeeded without another code change. Both failed candidates and the
startup failure remain preserved. Full arrival acceptance is therefore partial,
with the two natural building-door checklist items now checked.

## Live performance and lifecycle check (2026-10-16, 17:57-18:12 EDT)

Tested the deployed DLL with SHA-256
`DF7641EF88B9EC7066DE1C9C961C29FD36C97C629202F926F41C060E6083015C`
on Starfield 1.16.244, using a separate MO2 profile, private Settings values, and
a disposable QASmoke save. No native code changes were needed for this test.

| Measurement window | Ticks | Mean ms/tick | Worst tick ms |
| --- | ---: | ---: | ---: |
| Manual sealed idle | 2,528 | 0.0131 | 0.263 |
| Manual stowed idle | 3,174 | 0.0124 | 0.277 |
| Automatic stowed idle, retained manual override | 3,257 | 0.0154 | 0.601 |
| Automatic stowed idle, no override | 1,516 | 0.0132 | 0.228 |
| First removal, cold scene start | 2,068 | 0.0175 | 3.181 |
| Automatic equip, warm | 986 | 0.0136 | 0.468 |
| Automatic removal, warm | 1,149 | 0.0132 | 0.410 |

The four idle windows had zero inventory scans. A separate 0.0138 ms window
included three scans at its ending equipment invalidation and is excluded from
idle-only claims. Warm scene starts took 0.338-0.388 ms; the first removal's
scene-start call took 3.135 ms. No recorded Suit Protocol tick reached 4 ms.

Twelve log-backed checks passed: three initial complete manual cycles; correct
Constellation-to-UC-pilot helmet replacement while sealed and stowed; recognizing
an empty helmet slot and re-equipping; quickloading 1.589 seconds into an equip
scene; restoring separate sealed and stowed saves; and Automatic equip/removal
after loading. Native diagnostics and inspected screenshots showed the expected
helmet/proxy/hair state, no active/pending transition at endpoints, and no retained
hair suppression after removal. The game remained alive and was stopped after
evidence collection; no new crash log appeared.

These are elapsed times inside Suit Protocol's existing profiler, including
scene-start calls. They exclude initialization, some work before Tick's profiler,
and Animation's ongoing playback/rendering outside Suit Protocol. Cue zone timings
may also occur outside Tick and overlap other zones. Transition averages include
settling time and brief console periods; they are not active-animation-only
averages or whole-game/GPU frame times. Automatic tests changed vanilla's
hiding preference in QASmoke; ship ramps, outdoor atmosphere changes,
crowded-world FPS, and fine animation clipping still need separate acceptance.

Structured results and reproducible log assertions:
`build/live-performance/performance-results.json` and `analyze.ps1`.
Raw logs, command/input records, build hashes, and screenshots:
`build/live-performance/artifacts/20261016-215714-199-SuitProtocolPerformance/`.

## Idle-work simplification (2026-10-16)

Equipped-helmet lookup is cached until equipment/load/reconciliation invalidation,
so normal idle frames no longer walk inventory. Automatic observation uses one
hide-value sample and skips it during owned motion; environment probing reuses
its existing sample. Profile hot reload is now opt-in, eliminating periodic file
reads in the default configuration.

The retired ship-exit and activation listeners, diagnostic boundary tracker, and
their two obsolete test groups are removed. This supersedes the activation
callback routing described below. Ship environment classification, Automatic
mode, and the manual cycle remain. `helmetInventoryScan` in the existing profiler
exposes scan counts/cost; the focused live check above confirms zero scans during
unchanged-equipment idle windows.

The native DLL build and all 92 remaining core test groups pass. DLL/PDB and the
installed `profilesHotReload=false` setting were deployed with matching hashes
and Starfield closed. All 20 other files were preserved. Receipt and previous
files are under `build/performance-review/20261016-212308/`. Equipment swaps,
loads, and idle scan counts still need a fresh game session.

## Runtime/style review (2026-10-16)

Compared with the current OSF UI and OSF Settings sources. Removed repeated
`Clone3D` function/refcount/base-form audits, whole-object/child-array byte scans,
and unreachable duplicate version branches in event registration. Equipment
and activation callbacks now copy/retain their event data and perform inventory,
door, and ship queries in Animation's frame drain. Epoch rejection, synchronous
scene cues, ownership cleanup, and the recorded hide-value crash workaround remain.

The native DLL builds and all 94 existing core test groups pass. This is compile
and offline regression evidence. The subsequent focused live check above covers
equipment events, load cleanup, and clone rebuilding. Animation content and
presentation timing are unchanged.
The verified DLL/PDB were deployed to MO2 with Starfield closed; all 21 other
files matched their prior hashes. Receipt and previous binaries are under
`build/style-review/20261016-205940/`.

## Automatic mode (roadmap step 2)

Automatic is now the shipped default; Manual stays selectable. Vanilla's
hiding preference and environment conditions determine the target, separately
from owned cosmetic overrides (corrected by the arrival follow-up above).
`VanillaPresentationObserver` holds the committed state and submits the decision
as an automatic request. `Protocol` performs it as motion, defers it,
or yields to the silent instant swap. Combat, drawn weapon, sprinting,
airborne (jump, fall, jetpack), swimming, menu, loading, dialogue, furniture,
scripted scene, another OSF scene, and an unfitted helmet all defer motion.
**Wait for a clean moment** (5 s) bounds the wait. An unfitted helmet, failed
scene, or unavailable animation swaps instantly. Smart's tactical seal, safe-area
unseal, and ship-exit seal were retired. In Automatic, confirmed exposure
submits an ordinary deferrable seal instead of the critical instant one.

A 2026-10-16 15:54 crash in the deployed 14:31 DLL (pre-Automatic) faulted at
`Starfield.exe+197775F`. The fault is in the lock-free cached read of
`ActorValueOwner::GetActorValue` (RVA 0x19776F0). `ProbeEnvironment`
read the hide value while a helmet and weapon equip, dispatched on another
thread, rebuilt that cache. All hide-value reads now use
`StarfieldRuntime::ReadHideActorValue`. It repeats that fast path through
SEH-guarded reads, after verifying vslot 1 is the 1.16.244 function. A fault
keeps the last state and logs once; dirty or uncached values still use the
engine accessor. The race window itself is not reproduced offline.

Offline-verified (native DLL build and all 94 core test groups pass):

- Vanilla hide plays the removal; vanilla show on exposure plays the equip.
  Nothing changes on screen before the commit.
- Each deferral holds motion in both directions; motion starts animated once
  the window is clean. Manual and Instant-style requests are never deferred.
- The timeout falls back to the instant swap in both directions. Vanilla
  reasserting a decision does not restart it. The fallback never unseals
  without a confirmed breathable reading.
- Unfitted helmets, failed scene starts, failed scene ends, and unavailable
  animation all reach vanilla's state silently.
- A manual press countermands running automatic motion and cancels deferred
  motion. The override survives vanilla reasserts and yields to the next new
  decision after `Forget()`.
- Kinematic sprint and airborne classification covers ramp walking, latches,
  warps, cell changes, and stalled frames.
- Schema defaults match C++ (`mode` = `follow_game` / Automatic). Retired keys
  replay as ignored.

Not verified, and needing the in-game checks in
[PLAN-helmet-route.md](PLAN-helmet-route.md#milestone-2-automatic-mode):

- Continuous visual timing and absence of flicker at an area boundary. The
  preference is not rewritten per area by vanilla; its conditions decide visibility.
- Natural door reversal during a deferral, with the corrected policy observer.
- Sprint (6.5 m/s horizontal) and airborne (2.5 m/s vertical) thresholds.
  `DebugDumpProtocol` prints measured speeds.
- The `boolBits` swimming and scene-extra bits (scripted scene) on the player,
  including false positives at rest.
- Walking-pace removal on the ship ramp and through building doors, and the
  equip on the exposed side, are still visual checks.

The current candidate adds up to 8 cm lift, 1.5 cm forward clearance, and 18 degrees
of rear-rim tilt to both Lin contact motions. Six arm rotation tracks keep both
hands with the shell without stretching. Seated handoff error remains below
0.20 mm / 0.009 degrees; grip error remains below 0.34 mm / 0.059 degrees.
Both AFs pass the native importer, with other packed tracks and durations
unchanged. The hood window is now removal F62-69 and equip F65-71; native handoff
stays F63/F71. The existing native cleanup and optimized proxy code are unchanged.
See `HELMET_CLEARANCE.md` and `build/helmet-clearance/clearance-report.json`.
Rear/side-view presentation and the new swap timing need the user's game test.
All 85 core test groups pass with these timings, including interruption cleanup.
The two AFs and scene JSON were deployed to MO2 at 18:56 UTC on 2026-10-16,
with matching hashes and 20 other mod files unchanged, including the DLL.
The receipt is `build/helmet-clearance/deployment.json`; installed originals
are retained in `build/helmet-clearance/deployed-before/`. Start through MO2
and use the normal helmet toggle. For an already-running session, reload packs
between animations with `cgf "OSF.ReloadPacks"` before testing.

The preceding proxy optimization was confirmed in the 14:41 session: clone
0.317 ms (native 0.315), attach 0.045 ms (native 0.043), and hair updates
0.033 ms average / 0.154 ms maximum. The user accepted the performance but
reported rear-view transit clipping, which prompted the clearance candidate.
The log is retained in `build/proxy-setup/playtest-20261016-1441/`.

Previously, the user accepted the trimmed, reversed Lin removal preview in game.
Its exact AF bytes were promoted into both `head_to_stowed` and `head_to_held`,
with the accepted F62 hair/hood hide, F63 seated proxy/native handoff and commit,
and F66 release. Hold/stow stages and equip scenes are unchanged. This is a
content-only promotion; the native interruption/visibility implementation is
unchanged. Source rollback and integration evidence are in `build/lin-removal/`.
All 84 core test groups pass with the promoted scene timings. The removal AF
and scene JSON were deployed to MO2 on 2026-10-16 at 17:32 UTC with matching
hashes; 21 other mod files, including the native DLL, were verified unchanged.
See `build/lin-removal/deployment.json`; prior installed content is retained in
`build/lin-removal/deployed-before/`. A running game can load this content using
`cgf "OSF.ReloadPacks"` between animations, then use the normal helmet toggle.
The user subsequently accepted the normal-toggle motion before reporting the
rear-view clipping addressed by the current candidate above.

Before promotion, a separate trimmed, reversed Lin removal preview was prepared.
Its 141-frame contact clip preserves original-speed reach/lift, shortens the
chin adjustment, and blends into the existing held endpoint. It uses native
Suit Protocol cues at F62 (hair hide/hood show), F63 (proxy attach/native helmet
hide/commit), and F66 (hair/hood restore), followed by the existing hold/stow.
The command `cgf "SuitProtocolNative.DebugPreviewLinRemoval"` queues the private
`suitprotocol.preview.lin_removal` scene through the normal protocol, requiring
a visibly sealed Constellation helmet. The override belongs to that request;
ordinary removal and equip scenes were unchanged at that stage. Native build, Papyrus compile,
AF import, and all 84 core test groups pass, including preview interruption,
stale-cue, console deferral, world-reset, and request-isolation regressions.
Round-trip error is below 0.053 degrees / 0.29 mm; seated handoff error is below
0.20 mm / 0.009 degrees. Evidence is in `build/lin-removal-preview/`.
The DLL/PDB, native PSC/PEX, private clip, and preview pack were deployed to MO2
on 2026-10-16 at 17:16 UTC with matching hashes; 17 other mod files were verified
unchanged. The remaining Starfield process used the separate Intimacy test mod,
had no Suit Protocol module loaded, and all replaced targets passed exclusive
access checks. The receipt is `build/lin-removal-preview/deployment.json`;
previous installed files are in its `deployed-before/` directory. The user
subsequently accepted its in-game motion and requested the promotion above.

The user accepted the isolated Lin MQ101 equip preview. The normal equip scenes
now use that fitted clip with a 12-frame / 0.4-second initial pose for the engine's
pickup/held crossfade, followed by the complete original-speed lift and adjustment.
The result is 165 frames / 5.467 seconds. Both equip paths use hair/hood F68-71,
native helmet reveal/commit/seal sound F71, and prop destruction F73. Removal,
pickup, stow, held dwell, and the native interruption/visibility implementation
are unchanged. The normal scenes retain upperBody masks, the equipped-helmet
source, and free movement/camera; they do not run the preview launcher.

The native importer accepts the integrated AF. Round-trip motion error is below
0.000004 degrees with no measured translation change; seated contact error is
below 0.22 mm / 0.006 degrees. Core tests pass, including both retimed equip paths
and the existing interruption/hood ownership tests. Cue replay now uses actual
AF frame counts instead of stopping at frame 99, and validates cue/action/sound
marks against clip length. Evidence is under `build/lin-equip/`; source rollback
copies are in its `before/` directory. Normal-toggle pickup blending and swap
concealment still need the next user playtest.

The equip AF and scene JSON were deployed to MO2 on 2026-10-16 with matching
SHA-256 hashes. All 19 other files in the mod were verified unchanged, including
the DLL, removal clip, profiles, settings, and isolated preview. Deployment
evidence is `build/lin-equip/deployment.json`; the two previous installed files
are in `build/lin-equip/deployed-before/`. An already-running game can load the
new content using `cgf "OSF.ReloadPacks"` between animations, then closing the
console. The next normal Suit Protocol toggle uses the integrated sequence.

The user accepted the integrated motion but saw a one-to-two-frame hair flash
when the real helmet appeared. The 12:33 playtest recorded seven successful equip
windows with release immediately before show_head; hair/hood updates remained
fast (0.034 ms cumulative average / 0.172 ms maximum). The code explicitly restored
the old visible hair before requesting the native helmet reveal, matching that
reported gap. The new candidate reverses the F71 cue order and transfers current
hair/hood visibility to the native helmet without restoring obsolete saved bits.
Non-current targets and interruptions retain restore/retry cleanup. The new
handoff regression and all other core tests pass (83 groups), and the native DLL
build passes. Animation bytes and all cue frame numbers are unchanged. Evidence
and pre-change sources/logs are under `build/lin-hair-handoff/`; visual acceptance
of the handoff fix is pending.

The handoff DLL/PDB and scene JSON were deployed to MO2 after Starfield closed
on 2026-10-16 at 16:50 UTC, with matching SHA-256 hashes. All 18 other mod files
were verified unchanged. The deployment receipt is
`build/lin-hair-handoff/deployment.json`, with previous installed files in
`build/lin-hair-handoff/deployed-before/`. Restart Starfield through MO2 to test
the normal helmet toggle with this DLL.

A subsequent frame-pair report exposed an offset at the worn-to-proxy swap.
The two head-contact AFs now register the Constellation ground-model shell to its
worn `C_Head` skin binding instead of the earlier neck reference. Encoded contact
error is below 0.21 mm / 0.03 degrees; unrelated packed bone tracks are unchanged,
and both files pass the native Animation importer. See
[contact alignment](HELMET_CONTACT_ALIGNMENT.md) for reproduction and hashes.
Core tests pass, and the two corrected AFs are deployed to MO2 with matching hashes.
The user confirmed improved positioning in the follow-up playtest, which exposed
hair appearing inside the proxy when the worn helmet hides.

Initial independent hair timing suppressed at removal F24 and released
at F45; equipping suppressed at F40 and released before native reveal at F56.
The hood-contact timing update below supersedes those original marks. Scalp
visibility is temporary and owned per geometry; interruption, completion,
rollback, reconciliation, and loading clear it. The native DLL compiles and core
tests pass, including all four contact routes, every interruption reason,
stale/synchronous cues, failures, countermand, safety sealing, and load reset.
Actual hair suppression, clearance timing, and cleanup across real loads remain
an in-game acceptance gate. This logic has no Constellation form restriction;
unusual custom hair geometry may need additional matching.

The hair candidate DLL/PDB and scene JSON were deployed to MO2 after Starfield
closed on 2026-10-15. All three deployed hashes match the build/source; existing
settings, profile, and corrected AFs were preserved. Initial hair DLL SHA-256:
`2BBD4C1BF4589F348703F4C0E41108AE4AD55A2A6CC1C3EE06C1B67549E60389`.
Scene SHA-256:
`5B0A8F1BD2E715BF27BA39E826C06C661D16C84C68A30173C4F24341DB7533BE`.
This first hair build was superseded by the performance fix below. Its previous
DLL/PDB/scene copies are in
`build/hair-visibility/deployed-original/20261015-235904`; the deployment record
is `build/hair-visibility/deployment.json`. All 77 core test groups passed.

The 2026-10-16 playtest exposed a severe hair-maintenance performance regression:
160-804 ms ticks while suppressed, stopping at the manual countermand release
and returning at the next hide cue. Both hair.hide cues and countermand release
were logged; normal timed releases were not reached in that session. The hot
snapshot loop repeatedly used VirtualQuery-based diagnostic readers. It now
uses bounded, SEH-protected reads with image/RTTI validation, and caches scalp
matches until the facegen object list changes. Explicit hair timing zones and
restored-bit counts were added. Baseline logs are preserved in
`build/hair-visibility/perf-regression-20261016`; fresh live performance and full
timed release validation are still required.

The optimized DLL/PDB were deployed on 2026-10-16 after a successful native build
and all 78 core test groups. Deployed hashes match; scene cues, settings, and
profiles were preserved. Optimized raw-bit DLL SHA-256:
`9C314D154E4AE446EAB9D2F13B4E9D3B2A7D2DD0A39F04E7B45DFAFAD69BC4BD`.
The prior build is backed up in
`build/hair-visibility/deployed-original/20261016-001025`; verification is in
`build/hair-visibility/performance-deployment.json`.

The 00:10:54-00:12:43 playtest on 2026-10-16 confirmed the performance fix:
hair updates reached 0.022 ms average / 0.048 ms maximum, and all four suppression
windows logged their timed release and restored one owned bit. The cancellation
in that session occurred after release, so active-window interruption and real
load cleanup remain untested. The user's follow-up screenshot still showed hair
inside the proxy: raw-bit readbacks did not prove rendered suppression.

Static inspection of the installed 1.16.244 executable identified the missing
renderer update. The native NiAVObject visibility setter (ID 147242 -> 147241)
propagates through geometry vslot 0x1E0 and marks the graph dirty; direct bit
stores omit both. Hair hide, release, interruption, and replaced-object cleanup
now use the guarded native setter. Cue frames and the optimized scan are unchanged.
The native build and all 78 core test groups pass. The DLL/PDB were deployed to
MO2 at 00:39 on 2026-10-16 after confirming Starfield had closed. Both installed
hashes match the tested build; cues, corrected AFs, settings, and profiles are
unchanged. Native hair-only DLL SHA-256:
`92D0A421E45DA443FED79B26FD9514FDE0FBA03AE1E16269EBF04EAA7A80443F`.
The previous DLL/PDB are backed up in
`build/hair-visibility/deployed-original/20261016-003924`; verification is in
`build/hair-visibility/native-visibility-deployment.json`.
See `DEVELOPMENT.md` for the verified native call contract.

The 00:40:40 session then logged five native hair hide/restore windows, with
0.023 ms cumulative average / 0.062 ms maximum update cost. The user confirmed
hair no longer rendered but reported the bare scalp looked wrong. The requested
hood implementation now reveals the current helmet's own fitted flightcap/hood
geometry during the same hair-hidden window, restoring its native visibility
before hair returns or the worn helmet takes over. The Constellation helmet's
separate male/female flightcap addon and mesh names were verified in the installed
ESM/NIFs. Other helmets need a recognized separate hood model and a loaded matching
geometry; missing candidates are logged and retain the previous hair timing.

The first hood candidate built and all 81 core test groups passed, including temporary
visibility ownership in both directions, replacement, reused/retired load state,
and retry after a failed native restore. Existing cue and interruption tests
continued to pass. The DLL/PDB were deployed to MO2 with matching hashes at 00:59
on 2026-10-16, with Starfield closed. That candidate's DLL SHA-256:
`19773556E18D2FEB9EF0193A5ABE208F4ADD6A7E965CBF6264F5A8D3CE92A15F`.
The prior DLL/PDB are in `build/hood-visibility/deployed-original/20261016-005929`;
the verification manifest is `build/hood-visibility/deployment.json`. Scene cues,
corrected AFs, settings, and profiles were preserved.

The user saw a bare scalp with that candidate. Its 01:07/01:08 logs selected the
correct addon but matched no geometry; hair restores completed and update cost
was 0.038-0.040 ms average, 0.399 ms maximum. A fresh 08:27 session (PID 19800)
identified two causes: the loaded hood name is
`SpaceSuit_FlightCap_01_F_faceBones:0`, and helmet hiding culls its separate
`ExportScene` parent while leaving the leaf bit clear. Before/after snapshots
confirmed the same attached mesh and that the parent contains only the hood.

The corrected candidate accepts that specific name variant and reveals only
exclusive hood containers, rechecking child membership each active tick. Their
original cull states use the existing release/interruption/load cleanup. The
plugin builds and all 82 core test groups pass, including parent-only culling,
shared-container exclusion, and cleanup when a parent becomes shared. DLL/PDB
were deployed with verified hashes at 08:43 on 2026-10-16, with Starfield closed.
Current DLL SHA-256:
`33CD8B38E6440006448256110FBB60D1D9692DCEAA3B1833C2E00AC6BA9504A7`.
Evidence and deployment manifest are in
`build/hood-visibility/mesh-match-20261016-19800/`; the previous build is backed up
in `build/hood-visibility/deployed-original/20261016-084359`. Scene cues, corrected
AFs, settings, and profiles were verified unchanged.

The 09:16-09:19 playtest then matched/revealed the hood in all seven windows and
restored both hood and hair 1/1 in all seven. Combined hair/hood updates measured
0.026 ms average and 0.157 ms maximum over 387 calls. All four cancellations
followed timed release, so active-window interruption remains unproven live.
Evidence is in `build/hood-visibility/validation-20261016-091649/`. The user
reported that the hood appeared to work, but the hood-to-hair swap was obvious
after the helmet cleared the head.

The new timing candidate releases hair on removal at F29 (was F45), and hides
hair on equipping at F51 (was F40), in both variants of each contact clip. Removal
still arms at F24; equipping still releases before native reveal at F56. The
corrected Constellation carrier is about 4.7/4.9 cm from its seated position at
the new swap marks, instead of 30.8/21.2 cm at the old marks. Each override window
is now five frames, intended to conceal the swap under the moving shell.
Interruption/load cleanup and the runtime DLL are unchanged. All 82 core test
groups pass, including shipped-scene replay and all cleanup paths. Exactly four
JSON frame values changed; the scene was deployed to MO2 with Starfield closed
at 10:22 on 2026-10-16. Scene SHA-256:
`024D779DD5A7CB8DB463FA1BBB83760F1E676D0E8800A9F0165575614D96A558`.
The deployment manifest and previous scene backup are under
`build/hood-timing/20261016/`. DLL/PDB, corrected AFs, settings, and profiles were
verified unchanged. Actual concealment, hair clipping, camera angles, and
active-window interruption still need user acceptance.

The first user playtest reports that the cycle mostly works, with pose snaps both
between stages and when reversing during the held pause. The follow-up fix is in
the sibling OSF Animation runtime, rather than the Suit Protocol cue timing:

- Stage replacements capture the displayed, weighted pose. A narrower mask fades
  outgoing bones back to the engine pose, and compose-time rebinding holds the
  outgoing snapshot until an evaluated engine base is available.
- A stopped scene's remaining fade no longer blocks immediate scene playback as
  though it were active standalone playback. Active playback ownership checks remain.
- Native Animation compilation and all twelve engine-free suites pass, including
  new handoff, feathered-mask, dropped-bone, interrupted-blend, and restart cases.

The updated Animation build was deployed to the MO2 `OSF Animation` mod on
2026-10-15 after Starfield closed. Native compilation and all twelve suites were
rerun against the current checkout before installation. The deployed DLL matches
the build SHA-256:
`ED40E616A0F18D4CD23831BD9ED3CB20B5ABA065F9647857371A760F3F1858E0`.
Fresh visual acceptance must cover an uninterrupted cycle in both directions and
a second toggle during the held pause. These runtime fixes do not require new
Suit Protocol scene assets or a change to its pinned public SDK headers.

Initial revival deployment on 2026-10-15 to
`C:\Modding\Starfield\MO2\mods\Suit Protocol` as 0.2.0 used DLL SHA-256:
`A1978D59B3F97F88CC1133597DCEF11DB15D38EBC0F02436EF1998A4F90D0953`.
Retired payloads were removed. The existing profile's stow placement was retained
and missing handoff fields added; the original is backed up at
`build/deployment-backups/20261015-190056/profiles.json`.

| Area | Current implementation | Evidence / remaining gate |
|---|---|---|
| Animation | Scene 1.3; Engine 3.0 frame posts and world-reset invalidation | Native compilation against pinned 1.5.0 headers |
| Settings/input | Native Settings 1.1.2 client, schema, two unbound hotkeys | Schema/default/application tests; menu/hotkeys need live check |
| Removed stack | Overlay, Studio preview, OSF UI bridge, route generator/sidecars | Removed from source and deployment contract |
| Manual cycle | Head -> Held -> Hip and reverse; three-second dwell | Shipped scene cue replay; geometry needs live check |
| Countermand | Rollback before commit, reverse after; direct hand -> head only during dwell | Core tests include exit-to-hip reversal |
| Failures | Failed animated unseal retains head helmet; safe sealing fallback | Core regressions pass |
| Load replacement | Invalidate epoch/handles; adopt loaded world's state | Core reset/stale-event coverage; real load/quit unverified |
| Head contact | Lin equip with 12-frame pickup blend lead-in; upperBody clips, rightArm elsewhere; seal prop cleanup F73 | Isolated Lin motion accepted; normal-toggle blend and both rigs need visuals |
| Scalp hair/hood | Removal F24-29, equip F68-71; fitted hood and exclusive parent reveal; native ownership/cleanup | Hood shows and timed restores verified live at low cost; Lin swap concealment, active interruptions, and loads need playtest |
| Hip prop | Owned Clone3D, exact detach, cached attachment, profile handoff/settle | Retained implementation; Constellation geometry needs live check |
| Automatic/exposure | Default. Vanilla preference plus environment conditions trigger motion; owned cosmetic overrides, deferral list, 5 s timeout, instant fallback. Manual keeps the instant exposure seal | 97 core groups; see the arrival follow-up above for live results and remaining gates |
| Audio | Existing listener-relative seal/unseal WAVs | Live audio unverified |
| Broader helmets | Per-form profiles supported | ARMA fallback, material instances, and other fits deferred |

Offline visibility/ownership tests do not prove actual prop creation, skinning,
pivots, flashlight behavior, or camera presentation. Papyrus signatures and
binaries are unchanged. The transition fix has not yet had an in-game visual retest.
