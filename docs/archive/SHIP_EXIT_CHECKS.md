# Ship exit checks

This document retains evidence for the named builds. Current code and validation
are summarized in [implementation status](../IMPLEMENTATION_STATUS.md); the
2026-10-22 cleanup has not rerun these live scenarios.

## Recovery and ship regression (2026-10-21, 21:58 EDT)

The settled cleanup fix and preceding offline departure/arrival fixes are now
deployed locally. All 160 core groups pass in the production configuration.
Two fixed-candidate private runs completed 54 passing background assertions:
recovery/cleanup/save-load, companion lifecycle, cockpit idle/Get Up and exposed
exit, waiting companions, wall/pass-by/no-aim geometry, and breathable/docked
hatch travel with reload. The second run includes the Razorleaf layout.
Failed setup and scripted-trajectory attempts remain in the evidence; corrected
checks passed before deployment. The later live ordering checks below cover
the activation-ray and failed-scene paths with bounded private fault injection.

Production DLL SHA-256:
`696F3E71644CB3A9D4A3E08D8FEFE2F3B7A34FB44DAD5A592DB6BCDADC8DD11D`.
`suit_test_hooks=false`; cockpit, companion-delay and trajectory test markers
are absent. The normal DLL and matching symbols were backed up, copied and
hash-verified under the shared runner lock with Starfield closed. Other mod
files, the Default profile's modlist/settings, and original save/cosave hashes
are unchanged. Both owned games exited normally with code zero and all eight
registered temporary MO2 directories were removed. Receipt:
`build/local-deployment/20261021-215842-ship-recovery/deployment.json`.
At this recorded deployment, Default had Suit Protocol disabled.

This qualifies native state and scripted background geometry on the recorded
builds. Natural movement/controller feel, every rendered animation frame,
broader hull/station coverage and natural long-loading behavior remain separate.

## Installed production regression (2026-10-21, 22:29 EDT)

Run `20261022-022018-934-SuitCompanion` used the exact installed production DLL
listed above, without a candidate DLL override or guarded test natives. All
**21 checks passed** after restoring the copied seed between the three runners:

- `222137-companion-lifecycle.json`: eight checks for actor unload/return,
  deferred cleanup and replacement, settings changes during motion, real door
  travel, reversal during removal, and indoor return.
- `follower-regression.json`: nine checks for enrollment, independent arrival,
  the two-second shared-arrival stagger (measured **2.000 s**), waiting/resume,
  player-environment isolation, save/load, dismissal, explicit release and
  ordered replacement.
- `222605-held-dialogue.json`: four checks for automatic and explicit held
  removal through real dialogue, refusing new removal during dialogue, and
  keeping the player's held scene when the companion is released.

All 17 static captures were inspected. They show worn helmets outside, bare
heads and hip helmets indoors and after reload, restored native clothing after
release, and Sarah holding her helmet during dialogue. Sarah is outside the
manual-switch capture; Andreja's replacement view obscures her hip; the
post-dialogue view obscures Sarah's hip; the player is outside the dialogue
release view. Those specific details rely on native state, not those images.
Continuous motion, physical controls and natural follower pathfinding remain
outside this run's acceptance. Commands used the background native mailbox;
no keyboard/mouse or focus command was issued. Startup reported the game in
the foreground, so this run does not prove focus-preserving startup.

The installed DLL hash stayed unchanged. Every runner verified the original
save and sidecar hashes. PID `56624`, creation FILETIME `134371092275295232`,
closed normally with exit code zero at 22:29:14 EDT. The harness removed all
four registered temporary MO2 directories with no evidence warnings. Default
MO2 was reopened, and its modlist/settings hashes were preserved. No runtime
change, rebuild or redeployment was needed. Structured results, logs, captures,
payload identity and `production-verification.json` remain in the run folder.

## Live departure ordering checks (2026-10-21, 23:32 EDT)

Run `20261022-032829-081-SuitCompanion`, result
`233018-departure-races.json`, passed all five assertions:

- Withdraw approach before an uncommitted scene's failed completion: restore
  UNSEALED, with zero fallback-count increase and no replay for six seconds.
- Deliver a denied clearance refresh before activation: withdraw intent and
  clear the destination.
- Deliver the denied refresh after matching activation: retain the committed
  destination and sealed transit hold beyond normal clearance freshness.
- Activate the actual Cydonia exit afterward: remain sealed outside.
- Return through the actual entry door: restore ordinary indoor removal.

The test uses real approach polling and OSF scenes. A one-shot native control
modifies a real pending refresh's accessible result and optionally dispatches
the matching activation into the service before that reply. The failed-scene
case withdraws intent before commit, externally cancels the actual scene, and
injects failure into its genuine, ownership-checked end callback. OSF reports
explicit cancellation as result zero, so cancellation itself is not evidence
of a naturally failed scene. At 23:30:39.609 withdrawal occurred with
`visual=false`; the real callback arrived at 23:30:39.617. At 23:30:55.499 the
unactivated denied reply cleared intent; at 23:31:03.894 the activated reply
retained it. These checks prove handling of the forced orderings, not their
natural frequency. The controls are private-build-only, cell/epoch scoped,
one-shot, and bounded to a 20-second arming window.

The guarded DLL was
`1301D44B7E8C3ADB86380BE3E3DCC2E5497B0C2317D96E092AD26366D2C86F62`.
No production behavior fix was needed. The inspected failure-recovery capture
shows the player bareheaded with the helmet at the hip in Cydonia. Sarah was
disabled only in this unsaved geometry fixture. Native mailbox commands and
scripted motion were used; no physical input or focus command was issued.

Two invalid stimuli remain in the evidence: run
`20261022-031120-159-SuitCompanion` used internal StopTransition, which correctly
retired scene ownership before the asynchronous callback; run
`20261022-031624-284-SuitCompanion` used external cancellation but expected a
nonzero provider result. Neither exercised the intended failure branch.
The final fixture injects only that result on the real callback. All three
owned games closed normally and their 12 registered temporary MO2 directories
were removed. The final run verified unchanged original save/sidecar hashes.

The normal build was restored with `suit_test_hooks=false`; all 160 core groups
passed, and private test markers are absent from both normal and installed
DLLs. The rebuilt normal DLL is
`0E4D96176486C0076CEF6647D26FDDEA6EE4058C164312BA09E1FB92EB747C35`;
it was not deployed because the changes only add private test instrumentation.
The installed production hash remains the one recorded above. Default MO2 was
reopened after verifying no game was running; original profile and seed hashes
remain unchanged. Verification receipt: `build/departure-races-verification.json`.

## Additional station: The Den (2026-10-21, 23:28 EDT)

Run `20261022-031624-284-SuitCompanion` passed six checks at The Den:

- `232401-cockpit-Docked.json`: seated idle and actual cockpit Exit Ship keep
  both player and Sarah unsealed.
- `232720-safe-hatch-Docked.json`: a clear approach while facing away arms the
  docking hatch without sealing; reload before travel clears intent; actual
  hatch travel keeps both actors unsealed; reload after arrival restores them
  unsealed in the station.

The private setup loaded station ship `002AB7CF` in encounter `00214664` and
used vanilla `InstantDock`, which returned true. The Frontier reported docked,
not landed. Its inspected docking hatch `0427D810` led from cabin `04100136`
to `StationTheDen` (`002AB8F0`); cockpit travel reached that same cell. No
environment override was used. The reusable cockpit runner now accepts an
explicit station cell, retaining the Eye as its default.

All three captures were inspected. Arrival and post-reload images show the
bareheaded player in The Den; Sarah is outside their framing. The cockpit
image shows the docked menu without visible actor heads. Those companion and
seated helmet results therefore rely on native state. Commands used the native
background mailbox, with no physical input or focus command. Startup was in
the foreground, so this does not establish focus-preserving startup.

The guarded DLL was
`D53F5BF558E8D9F9201ED494D3C9226161140EFBF97DB79F0577E3638F03522D`.
No production behavior change was needed. The run also retains an invalid
scene-failure stimulus (explicit OSF cancellation reports success), separately
from these passing station assertions. Setup initially waited on a harness
menu list that omits TakeoffMenu; native Get Up dispatch and a furniture sample
resolved that setup wait. PID `26712` closed normally and all four registered
temporary MO2 directories were removed without evidence warnings.

## Earlier landed Frontier acceptance

The existing approach path passed background acceptance at the landed Frontier
on 2026-10-21. No ship-specific production change was needed for this hatch:
its actual teleport destination is readable, and the existing clearance and
directed-movement rules apply without aiming.

Run: `build/companion-acceptance/artifacts/20261021-161155-585-SuitCompanion`.
Result: `122206-ship-hatch.json`, five checks passed:

- Standing near the hatch did not arm departure.
- A lateral pass-by stayed unsealed; the endpoint had a clear authored-point ray.
- A directed approach with yaw zero, facing away from the hatch to the south,
  completed sealing inside the ship before activation.
- Actual hatch activation and travel retained the sealed helmet outside.
- Boarding the breathable ship again produced normal animated removal.

The ship was `Frontier_ModularREF` (`0003F7E8`), with interior cell `04100136`,
interior hatch `0427D815`, exterior hatch `0410056F`, and exposed exterior cell
`FF016A54`. These dynamic IDs belong to that run. Anticipation and the sealing
scene began at 12:22:39.794; exterior arrival was at 12:22:49.259. Return to the
ship was at 12:22:54.988, followed by removal at 12:22:57.108.

The runner uses native mailbox commands, scripted trajectories and real door
activation. It records sampled positions and requires sealing before the cell
change. Sarah was disabled to isolate the player and avoid actor obstruction.
This is not natural locomotion, companion ship-travel, or visual-motion acceptance.

Earlier exploratory trajectories encountered cabin collision, which displaced
the player and prevented a continuous directed approach. The first full runner
attempt, `122018-ship-hatch.json`, timed out establishing the unsealed baseline.
That result is retained. The final runner uses the hab corridor and reconciles
the idle presentation before measured intervals; no reconciliation is used to
produce the positive sealing result.

The test used DLL SHA-256
`6DFBAF4504CED9E5DA13F416059B18B0EC0B5FEE07710869F9B0985A19EFD139`, already
deployed at the airlock milestone, with scripts recompiled from the same
production sources. No production payload was changed. The owned game closed
normally with exit code zero, all four owned MO2 directories were cleaned up,
and the original save and cosave hashes remained unchanged.

## Offline activation-race check (2026-10-21)

Engine-free review reproduced a pending-clearance race in `DepartureIntent`:
an exposed exit was confirmed, a refresh ray was requested, the player activated
the exit, and the old ray then returned blocked/unknown. That reply revoked the
30-second transit hold even though activation had already committed it.

Matching activation now retires the outstanding request. The original hold
deadline, cell/reset boundaries, and normal clearance updates before activation
are unchanged. Unrelated activations do not retire the request, and activation
after clearance has already been withdrawn cannot start a hold. Two regression
groups cover those orderings. The first fails against the old code on lost
active departure/destination state; all 150 core groups pass with the fix.

At this offline milestone the normal releasedbg DLL built with test hooks
disabled, without deployment or game testing. Evidence:
`build/ship-offline-before.log` and `build/ship-offline-after.log`.
The 21:58 recovery deployment includes this fix. The later live departure
ordering checks above additionally exercise the delayed reply with private
fault injection into an actual clearance refresh.

## Offline cancelled-animation check (2026-10-21)

Review of the shared player/companion protocol reproduced another cancellation
ordering: an anticipated seal starts, the approach is withdrawn, then the scene
reports failure before its commit cue. The generic automatic-failure handler
still performed an instant seal, although the departure prediction was gone.

That failure now restores the starting presentation unless the current
environment confirms exposure. Cancelling alone still lets an active motion
finish. Renewed departure, a completed helmet commit, successful scene completion
and confirmed exposure retain their sealing behavior. Late events from the
failed scene cannot revive it. Two new regression groups cover these outcomes;
the restoration test fails before the fix and all 152 core groups pass after it.

The normal releasedbg DLL builds with test hooks disabled. Evidence:
`build/departure-cancellation-before.log` and
`build/departure-cancellation-after.log`. No game was launched or controlled
for that review. The 21:58 recovery deployment includes the change. The later
live ordering check above injects failure into a real withdrawn-scene callback.

## Offline delayed-companion review (2026-10-21)

The cockpit event remains acceptable for five seconds, but follower reports
expire after three. Source review found that a still-valid Exit Ship event
could therefore seal the player while failing to record the companion's
arrival window. If the event was recorded earlier, a subsequent wait for the
roster refresh used the session's loading path and cleared that window anyway.

An accepted event now records a provisional window for an already owned,
automatic companion previously observed in the same cabin. Temporary loading,
actor unavailability and roster refreshes preserve its original deadline.
Consuming it requires a fresh report selecting that exact actor as following,
an actual cell change, and the companion's own exposed environment. Waiting,
dismissal, replacement, safe arrival and world replacement withdraw the window.
Settings/release guards and the five-second expiry remain in force; neither a
refresh nor a duplicate event extends the deadline. Expired arrivals retain
ordinary environment handling.

The companion tick also samples the clock after command processing. An Exit
Ship callback may arrive after the frame-start timestamp and still be drained
in that frame; reusing that older timestamp incorrectly looked like a backward
clock jump to the new arrival window.

Four new engine-free groups cover stale roster before event processing, expiry
after arming, a temporary load, fresh follower recovery with an instant seal,
waiting/dismissal/replacement, duplicate/timeout/reset boundaries, staying in
the cabin, and unknown/breathable destinations. All 156 core groups pass. The
normal releasedbg DLL builds with test hooks disabled. Evidence:
`build/companion-arrival-offline.log` and `build/companion-arrival-build.log`.
No game was launched or controlled during that offline review and no payload
was deployed. The fresh recovery acceptance below subsequently exercised the
candidate; earlier cockpit acceptance used the prior code.

## Background companion recovery acceptance (2026-10-21)

Private run `20261022-011237-763-SuitCompanion`, guarded DLL
`054E399777B1357295D25100D0416CF4B6A31EC67E3F74C47B7F8835457B7FE9`,
passed all five `Run-CompanionRecovery.ps1` cases (nine assertions):

- `CleanupRoster`: a real native suit-hide conflict finishes cleanup while
  follower reports are unavailable; the same returning selection stays
  suppressed, and a confirmed dismissal/selection permits enrollment again.
- `DelayedArrival`: Exit Ship observes an unavailable roster. The natural
  report returns 1.956 seconds after the event callback (1.031 seconds after
  acceptance, plus its logged 925 ms drain delay). Sarah seals instantly in the
  real exposed exterior without a late scene. Arrival save/load stays sealed
  without replaying cockpit intent.
- `ExpiredArrival`: natural reports resume 8.049 seconds after the event.
  Timeout cleanup and ordinary exposure handling win; no stale cockpit instant
  seal occurs. Arrival save/load passes again.
- `PendingArrivalSave`: save and sidecar appear 2.343 seconds after dispatch,
  before the five-second arrival deadline, while the roster remains unavailable
  and no companion arrival seal has occurred. Loading restores sealed ownership
  and does not revive the transient window.
- `PendingSave`: a ship save retains dismissed Sarah's unloaded cleanup. After
  reload, selecting Andreja does not bypass Sarah's saved slot. Sarah releases
  at 21:20:55.478 EDT; Andreja binds at 21:20:55.496.

The recovery runner initially failed before travel because a local variable
collided with PowerShell's read-only HOME variable. That failed artifact is
retained; the corrected run passed. The early delayed-arrival JSON reports the
acceptance-to-recovery interval; its full log supplies the callback delay above.
The runner now includes that delay when checking the original deadline.
Private timing controls are bounded to 20 seconds, execute on the verified
frame drain, reset on load, and are absent from production builds. Vanilla
follower roles and real destinations still drive the behavior. These checks
do not prove natural delay frequency, controller input, or rendered appearance.

## Fresh ship and lifecycle regression (2026-10-21)

The same fixed candidate in `20261022-011237-763-SuitCompanion` also passed:

- All eight companion lifecycle assertions (`212156-companion-lifecycle.json`),
  including unloaded restoration, settings changes during motion, delayed
  replacement, real door travel and reversal during removal.
- All nine exposed cockpit assertions (`212614-cockpit-exit.json`), including
  following and waiting companions, idle/Get Up, instant arrival and return.
- Both breathable cockpit assertions at New Atlantis (`212810-cockpit-Breathable.json`)
  and both genuinely docked cockpit assertions at the Eye (`213145-cockpit-Docked.json`).
- Three breathable hatch travel/reload assertions (`213012-safe-hatch-Breathable.json`)
  and three docked hatch travel/reload assertions (`213332-safe-hatch-Docked.json`).
  Both actors remain unsealed before/after actual travel and reload; saved
  ownership returns without stale departure intent.

The actual docking hatch is `0427D810` in the Frontier cabin, with a teleport
target of the Eye interior `0001285B`. It comes from the vanilla ship quest's
docking-door collection. A failed setup correctly refused to test while the
player still occupied the pilot chair; native Get Up established the standing
fixture before the passing run. Native `player.moveto` alone does not prove
that furniture occupancy ended.

The continuous breathable approach attempt `212856-safe-hatch-Breathable.json`
did not arm and is retained. Its scripted positions arrived in large steps;
read-only harness snapshots were also roughly a second apart. Suit Protocol's
profiler separately showed 68,386 ticks in the session, averaging 0.0844 ms,
so those sampled observations must not be described as rendered frame rate.
The private test build now supports a bounded frame-drain trajectory, leaving
production thresholds unchanged. It rejects non-finite/distant/overlapping
paths, limits length to 10 m and duration to 1..10 s, and cancels on loading,
world replacement, cell change or a missed endpoint deadline.

New run `20261022-013947-526-SuitCompanion`, guarded DLL
`578AAFCF0541A7C6EBCE67917440F8D9443504DD0819A152B4D9DDF6B65BEFA1`,
passed all four breathable hatch assertions (`214130-safe-hatch-Breathable.json`):
clear approach with camera facing away arms without sealing, then real travel
and reload on both sides preserve both actors unsealed. Only private test
instrumentation differs from the preceding candidate. These are scripted
geometry/native-state checks, not physical locomotion or full visual acceptance.

The same run passed all four Cydonia geometry controls in
`214253-departure-approach.json`: no-aim exposed approach seals, a clear lateral
pass-by does not arm or seal, a real wall blocks an earned approach, and removing
that wall restores no-aim sealing. Sarah is disabled only in this isolated
geometry case to exclude actor obstruction; companion-enabled travel is checked
separately above. The temporary wall is removed by its recorded reference.

`214623-safe-hatch-Docked.json` passed all four docking approach/travel/reload
assertions with the camera facing away. An earlier attempt in this new run
again caught pilot furniture occupancy during setup; confirmed native Get Up
resolved it before the measured interval.

The second hull is a newly spawned `MantisShip_Template` (`0002CC6C`, Razorleaf),
created only in the disposable save at the loaded New Atlantis landing site.
Its native new-home notice was inspected and acknowledged with
`Game.RequestMessageBoxSelect(0)`. The generated exterior hatch starts locked;
inspection confirmed that state, and only that private hatch was unlocked.
This is a controlled hull-layout fixture, not acceptance of the Mantis quest.
For this run, home ship `FF03EC67`, cabin `FF03EC68`, pilot seat `FF03EC84`
(`PilotSeatDeimos`, base `00184719`) and interior hatch `FF03EC6E` were surveyed.
The installed master independently identifies its landing-door and seat bases.

Both Razorleaf cockpit assertions passed in `215318-cockpit-Breathable.json`.
All four hatch approach/travel/reload assertions passed in
`215436-safe-hatch-Breathable.json`, using the inspected corridor at X=0,
Y=0.509692 to -2.490308, Z=-4.55. Dynamic form IDs must be passed as signed
32-bit Papyrus integers; the initial unsigned inspection returned None, and
the corrected signed lookup resolved the actual hatch. The two reusable ship
runners now preserve the form-ID bit pattern when invoking Papyrus. Their
source-ship guard checks identity against the current home ship rather than
requiring a Frontier editor ID.

Inspected final captures show the bareheaded player at the Razorleaf landing
bay and inside the Eye. Native assertions separately establish companion
state; these images do not qualify every animation frame or physical control.

## Offline save/load and companion cleanup review (2026-10-21)

Follow-up source review found a second gap at cleanup completion: the runtime
only copied suppression when the current roster target matched the released
actor. During roster unavailability that target is zero, so a completed native
conflict release could lose its suppression even though the cleanup policy
retained it correctly. The candidate now takes the suppressed actor identity
from the completed session. Confirmed selection/settings changes still clear
the cleanup policy before this handoff; completion of a manual session adds no
automatic enrollment suppression.

A new core regression sequences owned presentation, roster timeout, completed
restoration, and same-follower recovery. All 160 groups pass; the guarded DLL
builds. The private `CleanupRoster` game case uses a real native force-hide
conflict with bounded cleanup/report delays to force this ordering.

The old handoff reproduced the bug in `20261022-011014-537-SuitCompanion`:
cleanup completed at 21:11:59.231 EDT with no suppressed actor, and Sarah
re-enrolled when the roster recovered at 21:12:04.542. The fixed candidate in
`20261022-011237-763-SuitCompanion` completed cleanup at 21:14:27.407, retained
`suppressed=00005986` while the roster was unavailable, and stayed released
after recovery. A subsequent confirmed dismissal/selection successfully
enrolled Sarah again. Both checks passed on October 21 local time. This is
native state acceptance with injected fault timing, not natural-delay or
rendered appearance acceptance. The remaining ship scenarios gate deployment.

- Baseline guarded DLL: `6818142393889D5A4569A0D22A111EDE82D240649632550315CD1B86FC33E65B`.
- Fixed guarded DLL: `054E399777B1357295D25100D0416CF4B6A31EC67E3F74C47B7F8835457B7FE9`.
- Core/build logs: `build/cleanup-handoff-core.log`, `build/cleanup-handoff-build.log`.

Review found that the fallback for an unavailable follower roster could weaken
an existing cleanup request. A presentation conflict starts release with
automatic re-enrollment suppressed. If cleanup is still pending when the
roster's recovery window expires, the old generic release request replaced that
policy with "retry allowed." The same follower could then be re-enrolled after
restoration without any confirmed selection change.

Cleanup now records why release was requested. A missing roster preserves the
current re-enrollment policy; a confirmed selection change or settings change
still permits retry, while explicit release and presentation conflicts suppress
it. A timeout that starts cleanup by itself still permits a later retry. Release
also discards a pending cockpit-arrival window immediately. Ownership is still
retained until native presentation restoration and saved-slot cleanup finish.
No save-record format or serialized ownership fields changed.

The extracted prior cleanup policy fails the missing-roster regression. With
the fix, all 159 core groups pass, including confirmed-change retry behavior.
An additional matrix covers 1,024 save/load combinations across original
helmet/suit preferences, exposed/breathable cells, continued control versus
release, and every point between the three actor-value writes. It verifies
restoration of the original values, rejection of old-generation cleanup, and
retention of the companion slot until restoration completes. These model the
save boundary; they do not establish actual engine write/save interleaving or
rendered cleanup in a live game.

The normal releasedbg DLL builds with test hooks disabled. Evidence:
`build/companion-cleanup-before.log`, `build/companion-cleanup-after.log`, and
`build/companion-cleanup-build.log`. No game was launched or controlled and no
payload was deployed. Live acceptance still needs save/load during ship travel
and deferred companion cleanup with a delayed follower refresh.

## Safe hatch follow-up (2026-10-21)

Run `20261021-204415-840-SuitCompanion`, result
`165225-safe-hatch-Breathable.json`, passed actual Frontier hatch activation
and travel to New Atlantis with Sarah following. Both actors began in
`04100136`, arrived in `NewAtlantisSpaceport03` (`000125AC`), and remained
unsealed through the fade and another three seconds. No sealing scene or
departure anticipation started. No environment override or companion relocation
was used. The inspected capture shows the bareheaded player outside under the
ship; Sarah's result is native state evidence.

The earlier approach attempts are retained separately. Two failed the geometric
clearance assertion; a closer endpoint obtained clear LOS but never armed the
continuous approach. Recorded native position samples advanced at roughly one
second intervals, beyond the policy's 0.75-second maximum sample gap. This is
not safe-destination approach acceptance. The travel-only pass deliberately
skips that claim. The docking attempt also remains failed: the surveyed
`ShipCockpitHatchDbl1` was not the docking exit, and the player had become
seated while establishing the fixture. Neither failed setup justifies changing
production sealing behavior.

The test DLL was
`02D4D1900101FB8C9D1093FA27A0380C1B3B915A238E9B5133CAE1CD8869624A`;
its only new native code was test-gated door discovery. Production logic and
the existing deployed DLL were unchanged. The game closed with exit code zero
and all four owned MO2 directories were removed. The next docking check needs
the vanilla player-ship docking-port collection instead of ordinary door records.
Helpers for that survey, another hull and safe-exit reload checks were prepared
but remain uncommitted and live-unverified. A new OSF Intimacy production run
acquired the shared runner before the next launch; it was left undisturbed.

## Cockpit Exit Ship (2026-10-21)

### Companion follow-up

Run `20261021-173417-326-SuitCompanion` found a real regression: Sarah began
sealing at 13:36:15.072, after exposed arrival at 13:36:13.575. Idle and Get Up
were already correct. The failed result and normal shutdown are retained.

The accepted event records a five-second arrival window for the automatically
owned companion previously observed in the same cabin. The offline follow-up
above permits a delayed roster to refresh within that original window; a fresh
matching follower report is required before consuming it. That actor must
actually leave the cabin and independently report exposure.
Safe arrivals, expiry, world resets, disabling the feature, and release discard
the window. Remaining inside cannot trigger it. This bypasses ordinary motion
and stagger only for this confirmed cockpit arrival.

Run `20261021-173803-071-SuitCompanion`, result `133923-cockpit-exit.json`, passed
nine background checks covering both actors' idle/Get Up behavior, exposed exit,
indoor return and waiting. Both actors sealed on the same verified frame at
13:39:52.602, 860 ms after Exit Ship, while the fade was active. Neither started
a late sealing scene. Sarah followed via normal ship travel in this final run;
no companion repositioning was needed. On the waiting repeat she stayed in
`04100136`, unloaded outside, with no owned seal or scene.

The private DLL was `C09AD7C8536C2CA486833A27653A924F3498EC6D8E7825D5689FDE21FA394381`.
All 148 core groups pass, including the companion window's origin, waiting,
unknown/safe destination, expiry, duplicate and reset cases. Post-fade capture
confirms the player's worn helmet; Sarah was outside the camera, so her result
is native state/timing evidence rather than visual inspection. The owned game
closed normally with exit code zero and its four temporary MO2 directories were
removed. Original save/cosave hashes remain unchanged. The normal companion
update was deployed after the destination checks below.

### Breathable cockpit exit follow-up

Run `20261021-174203-356-SuitCompanion`, result `134337-cockpit-Breathable.json`,
passed seated idle and actual New Atlantis Exit Ship for player and Sarah.
Vanilla `SQ_PlayerShipScript.DebugCreateHomeShipLanded` placed the Frontier at
the real `NewAtlantisShipLandingMarker` (`00023605`). The native ship state was
landed, not docked; the actual exit marker (`04100680`) classified BREATHABLE.
At 13:43:51.332, the Exit Ship event correctly declined anticipation. Both actors
arrived in `NewAtlantisSpaceport03` (`000125AC`) and remained unsealed after
the fade and another three seconds, with no sealing scene or instant seal.
The WGC capture is inconsistent with the native arrival: it shows the player
bareheaded but retains a cabin view. It is not visual spaceport acceptance.
Both actors' destination and helmet results are native state evidence. No
environment override was used. The run ended with normal exit code zero and
cleanup of all four temporary MO2 directories after the docked checks below.

### Docked cockpit exit follow-up

The same run's `135002-cockpit-Docked.json` passed docked seated idle and actual
cockpit travel for player and Sarah. The Frontier reported `landed=false`,
`docked=true`, `inSpace=true`; the native cockpit probe returned no landed
marker. At 13:50:16.290, Exit Ship correctly declined exposure anticipation,
then both actors arrived inside `ssTheEyeInt` (`0001285B`) and remained unsealed
after the fade and an additional three seconds. No sealing scene or instant
seal occurred. The station's fresh native policy allowed helmet removal.
Inspected captures confirm the player bareheaded inside the Eye.

Initial setup at generic Jemison orbit returned `dockResult=false`. The Eye
belongs to its own `scTheEye` encounter; loading that encounter and repeating
vanilla docking established the real docked state. The first measured docked
attempt, `134831-cockpit-Docked.json`, reached the correct destination with both
actors unsealed but failed an overly strict planet-atmosphere assertion.
Stations have no planet atmosphere, and this path intentionally leaves the
prediction unresolved. The corrected assertion requires actual Eye interior
arrival, fresh native `canHide=true`, no force-hide override, and no exposure
classification. Both failed setup/assertion records are retained.

Fresh run `20261021-175110-758-SuitCompanion` validated the corrected reusable
fixture directly from the copied seed: load the Eye encounter, move the home
ship there, and call vanilla `InstantDock`. It returned true at 13:52:44.
`135304-cockpit-Docked.json` repeated both passing checks; actual Exit Ship
arrival was at 13:53:18.290. The inspected post-fade capture shows the bareheaded
player and the Eye station HUD. Normal shutdown returned zero and all four
temporary MO2 directories were removed.

### Earlier local deployment (13:53 EDT)

At 13:53 EDT the normal DLL and symbols were backed up, copied and hash-verified
in the configured MO2 Suit Protocol mod. The unchanged setting schema was also
verified; unrelated files and original seed hashes were preserved. The game was
closed and the shared runner lock held. All 148 core groups pass; the normal DLL
contains no cockpit test native. Receipt:
`build/local-deployment/20261021-135357-companion-cockpit/deployment.json`.

- Runtime-tested guarded DLL: `C09AD7C8536C2CA486833A27653A924F3498EC6D8E7825D5689FDE21FA394381`.
- Deployed normal DLL: `D65835D4BA401D55F3C5DAE0D7D45ED0EE575E41986C3C55B3964949967911DB`.

These binaries share the tested production sources; the test dispatch native
accounts for their intentional difference. The normal DLL's build/deployment
proof is separate from the guarded build's live acceptance.

### Player implementation and initial acceptance

Automatic mode now handles the distinct `TakeoffMenu_ExitShip` event. While
seated in the takeoff menu, the verified frame drain samples the actual landed
exit marker at 5 Hz. The event callback copies scalar evidence only. Evidence
must be at most 0.5 seconds old when the event arrives; queued events expire
after five seconds and cannot cross a world-reset epoch. A landed destination
must be confirmed exposed. Docked/unresolved destinations retain ordinary
policy. Manual mode and disabling departure anticipation disable this handling.

The cockpit path has no reliable animation window. In the observation run
`20261021-164738-410-SuitCompanion`, the next frame already observed the exterior
900.3 ms after the native event. Consequently, accepted cockpit departure uses
an instant seal during the fade. If travel has already changed the cell, fresh
exposure at arrival is also required. If still inside, a bounded cabin hold
prevents removal before travel. Native travel is never delayed. Sitting and
Get Up are not departure events.

Run `20261021-165313-345-SuitCompanion` passed four background checks:

- Pilot-seat idle remains unsealed.
- Native Get Up returns to the cabin without sealing or leaving the cell.
- Native Exit Ship seals instantly during the fade, with no late helmet scene.
- Real hatch boarding restores normal indoor removal.

Exit was dispatched at 12:55:37.399 EDT; the verified frame accepted it and
sealed at 12:55:38.313 (914 ms). The source was `04100136`, ship `0003F7E8`,
and native landing marker `04100680`. Core tests cover stale/missing evidence,
safe/unknown arrival rejection, seated deferral, and retiring in-flight motion.
The observation run's initial ordinary seat activation failed; vanilla
`Actor.MoveToFurniture` established the seated fixture. That failed setup and
the earlier native-script compiler failure are retained in the artifacts.

Final run `20261021-170000-531-SuitCompanion` repeated all four checks after the
lifecycle guard and CommonLib binding update. Exit was dispatched at
13:02:58.821 EDT and sealed at 13:02:59.724 (902.9 ms), while the fade was still
active. The inspected post-fade WGC capture shows the helmet worn outside.
The game closed normally, and all four registered temporary MO2 directories
were removed. Original save/sidecar hashes are unchanged.

The normal build was rebuilt with `suit_test_hooks=false`; the test native's
script name is absent from that DLL. All 147 core groups pass. At 13:03 EDT,
the normal DLL, PDB and setting hint were backed up and hash-verified in the
production MO2 mod with the game stopped and shared runner lock held. No
production Papyrus change was needed. Receipt:
`build/local-deployment/20261021-130350-cockpit-exit/deployment.json`.

- Runtime-tested guarded DLL: `C0751DE1629E3E09A26DEA80794F164C12B7CD729D0C18790186D01138033A58`.
- Deployed normal DLL: `CAB5ACB76E295799E474CEE1E9883102D1779C67A97180326E028AB73F5C0B19`.

The DLL hashes differ intentionally because the private build includes the
event-dispatch test entry point. The normal build uses the same production
sources; its build/deployment evidence is separate from that runtime test.

The CommonLib getter is now verified as AddressLib 93873 (RVA `1678CF0`),
source `6221718`, vtable `4C919C0`, for 1.16.244. Native landed predicate 119909
and marker selector 119957 match the game's own travel worker. Canonical proof
is in OSF RE's `ui.takeoff_menu` context module. Local runtime adapters validate
these bindings and do not use the game's generic fallback destination marker.

This is native-event/background acceptance, not physical button/controller
acceptance. The follow-up sections above cover companion departures, one
breathable landing site, docking at the Eye and a second hull (Razorleaf).
Natural long loads, broader hull/station coverage and hands-on
visual/controller acceptance remain open.

## Narwhal multideck layout (2026-10-22)

Eight additional background assertions passed on the generated Narwhal hull.
The test DLL was `D79A36B3BCCDCCBBAAEC2510418575DFA9219595C5755FFBFAA6A366E7A23C0C`,
using the same production sources as the installed build, with private test
hooks. The production DLL remains
`696F3E71644CB3A9D4A3E08D8FEFE2F3B7A34FB44DAD5A592DB6BCDADC8DD11D`.
No production behavior or asset changed. Normal-speed sampled production
motion coverage is documented separately in `MOTION_VALIDATION.md`.

`Asp_Cruiser_C_Taiyo_Orca_Narwhal_Template` (`000F3076`) was identified in the
installed master. The live cabin survey found furniture and doors around
Z=-6.06, -2.56 and +0.94 m, and a pilot seat at Y=25.49 m, unlike the earlier
Frontier and Razorleaf fixtures. The lower-deck capture also shows its ladder.
This establishes a different multideck layout; it does not qualify natural
ladder navigation or every room's approach geometry.

Run `20261022-040016-569-SuitCompanion` passed six assertions:

- `001203-cockpit-Breathable.json`: player and Sarah remain unsealed while
  seated idle and after actual cockpit Exit Ship to New Atlantis.
- `001258-safe-hatch-Breathable.json`: a clear, directed, camera-away approach
  arms without sealing, the actual hatch exit retains both actors unsealed,
  and save/load before and after travel restores ownership with no stale intent.

For that run, home ship `FF0257C4`, cabin `FF0257C5`, pilot `FF0257D7`
(base `00184717`), interior hatch `FF0257CE`, and exterior hatch `FF0258BF`
were surveyed. The measured lower-deck approach uses X=0, Y=-9.65 to -11.2,
Z=-6.06285, ending 1.95 m from the hatch. Its destination is the real
New Atlantis exterior cell `000125AC`. Reviewed captures establish the cabin
layout and bareheaded player at the landing bay; companion state comes from
native assertions, not those camera angles.

Initial setup failures are retained. The cockpit exit destination is not a
ship spawning marker; the quest's `PlayerShipLandingMarker` is. Replacing a
ship while aboard prevented vanilla from disabling the old hull and raised a
pausing new-home notice. The inspected notice was acknowledged through
`Game.RequestMessageBoxSelect(0)`. Loading the landing area's world cell was
also necessary to resolve the generated exterior door, which initially starts
locked. Only the new disposable hull's hatch was unlocked. These setup attempts
are not counted as passed behavior assertions.

The corrected `CreateNarwhal` fixture requires a landed, undocked home ship,
moves the player outside, confirms the old hull can be disabled, and then
creates the replacement at the actual marker. It unlocks only that generated
hatch. A fresh run, `20261022-041441-587-SuitCompanion`, verified creation and
real boarding without the manual recovery steps. Its home/cabin/seat were
`FF025693` / `FF025694` / `FF0256A6`.

That run passed both `Run-CompanionRecovery -Check DelayedArrival` assertions
on the real exposed Chawla exterior. The unavailable roster recovered 2.2491 s
after the cockpit event, within the original five-second arrival window. Sarah
sealed instantly without a late equip scene. Reloading the private arrival
save restored sealed ownership without replaying cockpit intent. The recovery
runner now converts unsigned dynamic form IDs to signed Papyrus integers
without changing their bit pattern, matching the other ship runners.

An additional return/stagger attempt is **not a timing pass**. Both actors
finished unsealed, but Sarah used the bounded automatic fallback, so there were
no paired scene starts to measure. One return ended in furniture. A subsequent
restraint attempt also failed to establish a usable stationary control.

Diagnostic replay `20261022-042456-124-SuitCompanion` adds read-only body samples
to the private ship fixture. From 00:28:14 through 00:28:20, Sarah moved from
approximately Y=-9.26 to -0.14 m, then entered furniture (`sitState=2`). During
those samples she was neither in a Papyrus scene, drawing a weapon nor in
combat. Native state separately records the fallback and settled unsealed
endpoint. This is consistent with motion/furniture deferral and supplies no
evidence requiring a production change. It does not qualify a stationary
two-second stagger on this hull. The failed timing assertions remain in the
artifacts, and those two runs retain blocked outcomes for this open check.

The replay also remapped generated references: the observed cabin became
`FF021196`. Its first timing attempt correctly failed the stale cell guard;
the follow-up derived the current cabin from the actual exterior door's
teleport destination. Reference IDs in these reports are run-specific.

All owned games closed normally and registered private MO2 folders were cleaned.
The original seed and cosave, Default mod list/settings and installed production
DLL were hash-checked unchanged. Test hooks were disabled again and the normal
build restored. No new production deployment is needed for these test-only
changes. Physical input/controller feel, every-frame motion, natural long
loads and the stationary Narwhal return timing remain outside this acceptance.
