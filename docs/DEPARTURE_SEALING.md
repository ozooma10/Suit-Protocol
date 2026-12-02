# Anticipatory sealing

**Background checks passed (2026-10-21):** a real wall blocks sealing, a clear
lateral pass-by does not arm intent, and a clear approach seals while the camera
faces away. The tested interaction-point ray fix is deployed. Companions can
also obstruct the ray; natural walking and other layouts remain unverified.
See [the evidence and limits](archive/DEPARTURE_VALIDATION.md).

Automatic mode finds the nearest nearby load door and measures the player's
range and movement toward it. Proximity nominates the door; sustained movement
into the doorway confirms an approach. No reticle targeting or camera direction
is required. A native access check (with the read-only Papyrus query kept as a
cross-check) confirms accessibility and direct line of sight before native code
resolves its actual teleport
destination and evaluates the existing vanilla atmosphere condition and
not-sealed location keyword there. A confirmed exposed exterior starts an
anticipated-exposure request for the player and the automatically managed
companion in the same departure cell.

Anticipation is built into Automatic mode and has no setting. Manual mode does
not anticipate; the destination decides there.

## Recognizing a departure

Cycling airlocks use a separate activation path, described in
[Airlock cycles](AIRLOCK_CYCLES.md). The approach rules below apply to teleport
doors. Both paths run only in Automatic mode.

Proximity alone starts nothing. A player standing still never gives up
distance. The intent
arms only when all of these hold at once:

- the player has moved toward the doorway continuously for **1.0 second**;
- that approach has closed at least **1.0 metre** of range;
- the player is within **3.0 metres** when the intent arms.

Each horizontal movement sample must point toward the door (heading cosine
at least 0.8), with its projected path passing within **0.75 m** of the door's
origin. This rejects lateral pass-bys even while their distance is decreasing.
Steps below 2 cm count as stationary. Stopping before arming clears accumulated
approach time/distance; stopping afterward preserves it. A sample gap longer
than 0.75 s starts fresh instead of joining movement across a pause.

Nomination reaches **6 metres** and scans loaded references in the current
interior cell at most five times per second. Deleted, disabled, locked and
non-teleport doors are excluded. The nearest eligible door wins; the current
candidate is retained when it is within 0.5 m of the nearest to prevent repeated
switches between adjacent doors. Only IDs and position/range values survive the scan.

Looking around or stopping beside the exit preserves an armed approach.
Retreating **1.5 metres** from the closest point withdraws it and requires a
fresh approach and destination reply. A small step straight back is tolerated;
turning movement sideways withdraws immediately and invalidates pending replies.
Looking around while stationary still does nothing. Losing
the nearby candidate has a one-second grace period. `DebugDumpProtocol` prints
the nearby door, range and armed flag for in-game calibration.

The access check uses
`Game.GetPlayer().HasDirectLOS(exitRef, "C_Head", "LookAtNode")`, from the
player's head to the door's authored interaction point.

`DepartureAccess` performs the same check natively on the frame drain. Each
call is the engine path behind the Papyrus call, traced on 1.16.244:
- `IsLocked` is `GetLock(ref)` (Address Library 64290), which reads `ExtraLock`
  and then a shared-lock fallback, tested against flag bit 0;
- `IsDoorInaccessible` (118516) is a door base object plus reference form
  flag `0x100`;
- `HasDirectLOS` (118345) forwards to worker 116267, called with the same node
  names.

These calls live in `ReferenceState`, shared with the airlock check. Every
function's address and prologue is checked at startup, and a mismatch in any of
them sends both checks back to Papyrus. While the native check works, it completes
each query on the same frame. Papyrus is still asked with the same token, and
each distinct `[DepartureCheck]` agreement or disagreement per door is logged
once. The native path is statically proven only; retire
`SuitProtocolDeparture.psc` after in-game agreement on clear, blocked, locked
and companion-obstructed approaches. It also checks that the
player still occupies the source cell. An obstructed/failed query supplies no
destination evidence and cannot start sealing. The check refreshes once a
second while armed; a blocked refresh, including a companion obstructing the
ray, withdraws prior clearance. Missing nodes fall back to reference origins
and can cause conservative refusals. Tokens,
deadlines and approach resets reject late replies after a turn or retreat.

Both actors retain their existing scene, interruption, fitting and deferral
rules. In breathable air, a matching automatic companion motion waits until
two seconds after the player's scene starts. This separates both anticipated
sealing and indoor removal; actual exposure bypasses the delay. The real
equipment and all gameplay statistics remain unchanged.

## Bounds and cancellation

- The door must be in the player's interior cell, within six metres, have
  teleport data, and be unlocked, enabled and accessible. The approach
  thresholds above must then arm the intent.
- Unknown destinations and interior destinations do not start anticipation.
- Walking away, turning aside, blocked clearance or losing the nearby door withdraws intent. Cancellation removes queued departure
  work, but an already-started sealing animation finishes normally. Ordinary
  indoor policy then animates removal, after the settle described below.
  Approaching the exit again before sealing finishes renews the intent and keeps
  the helmet sealed. A separate interruption still settles the scene, without
  retrying withdrawn departure work. Manual requests and confirmed exposure
  retain their ownership.
- A seal that reached its commit cue holds for **Settle after an animated
  change** before automatic policy may reverse it, so the indoor removal is
  queued rather than started. Approaching the exit again during that window
  supersedes the queued removal and it never plays. The settle is cleared by an
  environment-class change, so real travel to vacuum still seals at once, and
  it never delays a manual toggle or a confirmed-exposure seal. The commit cue
  is the only thing that earns it: an instant swap, a scene that ended without
  the cue, and a forced finish all earn nothing.
- Destination evidence expires after 2.5 seconds unless refreshed. Queries have
  a two-second deadline; tokens survive resets and cannot cross candidate/cell
  changes or a withdrawn approach to the same door.
- Activating the recognized exit retains intent through a fade, for at most
  30 seconds. Repeated activation does not extend that bound. Loading, a new
  world, reconciliation and leaving Automatic mode clear intent.
- Explicit diagnostic companion bindings do not participate. A waiting,
  dismissed, unloaded or different-cell companion keeps its existing lifecycle.

The mod does not block door activation or hold up travel. Quickly activating an
exit can still leave insufficient time for a complete animation; the existing
destination policy then handles the transition. Cockpit menu travel, open ramps,
scripted activators and destinations without readable teleport evidence are
outside this first implementation.

The movement projection predicts a path into the doorway; it cannot know that
the player plans to turn later. A path passing inside the 0.75 m doorway margin
is deliberately treated as an approach. Direct LOS is a geometric obstruction
check, not navigation/pathfinding, and unusual door roots/collision can cause
conservative refusals. A solid wall and clear pass-by at Cydonia passed live
background checks. Natural walking, other corridors and adjacent-door layouts
still need acceptance. Historical reticle-based results below do not qualify
this scanner.

## Obstruction and pass-by build/deployment (2026-10-21)

The releasedbg DLL and all 138 core groups pass. New cases reject lateral
pass-bys and late replies after a sideways turn, accept a diagonal approach,
and reject/revoke simulated blocked-clearance replies. The production LOS
script and revised movement fixture compile; runner syntax and settings JSON
pass. Subsequent engine obstruction and no-aim checks passed with the authored
interaction-point ray; see the linked background report. Natural walking and
unusual doorway layouts remain unverified.

DLL, symbols, departure PEX/source and settings schema were backed up and
deployed at 05:23 EDT under the shared runner lock with Starfield stopped.
All five installed hashes match, with unrelated files checked unchanged.
DLL SHA-256: `C954387D07955060E6DE1B2C6C9ACC5146F2B56DBD703EA4C94809EAEC7CC785`.
Departure PEX SHA-256: `7BE48F6585BC00736FE74BB4C8B4104A5C6AA3D13FD9C93984989AED0A187BCB`.
Receipt: `build/local-deployment/20261021-092321-departure-clear-approach/deployment.json`.
The receipt retains uncommitted source changes relative to `85e999a`.

The subsequent 06:21 EDT deployment replaced only the departure PEX/source
with the live-tested interaction-point ray. Current PEX SHA-256:
`11CB50FAA276667D2A8712B8AEC888CB5FB72CECBD9452C0941C6BA0298E406B`.
Receipt: `build/local-deployment/20261021-062157-departure-authored-ray/deployment.json`.

## Earlier no-targeting build and deployment (2026-10-21)

The native releasedbg build and all 133 core test groups pass, including retreat,
fresh approach, stale destination replies and empty-cell nomination. The revised
departure runners use the real nearby-door discovery with positional steps and
the camera facing away; PowerShell syntax and the Papyrus positioning helper
compile pass. The runners have not run live, and positional steps do not prove
natural walking behavior.

DLL, symbols and settings schema were backed up and deployed at 05:01 EDT with
Starfield stopped and the shared runner lock held. Unrelated files were checked
unchanged. DLL SHA-256: `3FB15401754EE39170EC26DAF36B238A048B2095A77FBD78584C53A17B6EDBBB`.
Receipt: `build/local-deployment/20261021-090102-departure-no-targeting/deployment.json`.
The receipt retains the uncommitted source changes relative to `85e999a`.

## Native destination evidence

Starfield 1.16.244.0's Papyrus `GetTeleportCell` follows the destination reference's
ordinary parent-cell pointer. The Cydonia pair `002B3BC7` -> `002DC7E0` demonstrates
that the pointer can be null while the destination still has a persistent cell.
The first query-only fixture therefore correctly declined to anticipate.

Read-only inspection of the owned second fixture confirmed the actual teleport
handle resolves to `002DC7E0`, with a null ordinary parent cell and a persistent
cell extra. The adapter now uses that exact destination reference and the native
persistent-cell fallback. It does not scan unrelated destination references or
infer the destination's air from the source planet.

Static evidence from the installed executable: Papyrus getter RVA `2075100`
reads extra type `29`, payload pointer at `+18`; helper `2CDFD0` resolves the
handle at payload `+8`. The persistent-cell helper at `512F00` reads extra type
`0B`, cell pointer `+18`. Raw reads are guarded and cell identity is resolved
before use. Handle resolution uses CommonLib's existing owning pointer API.
The reticle slot at player `+F90` has separate prior 1.16.244 runtime evidence
in OSF RE's `gameplay.crosshair_pick` module and was confirmed against the real
Cydonia exit in these fixtures. The current dependency's commented member offset
does not match its compiled layout, so this adapter uses a guarded read.

The atmosphere form delegates to vanilla `BodyHasKeyword` checks. Its native
planet resolver at RVA `910690` also follows the persistent-cell fallback when
the normal parent cell is null. The live Lodge door pair `0006BB50` -> `0005C480`
is a negative control: it reports `BREATHABLE` with neither actor anticipating.

Diagnostic artifacts retained:

- `build/companion-acceptance/artifacts/20261021-044950-813-SuitCompanion`
- `build/companion-acceptance/artifacts/20261021-045707-362-SuitCompanion`

Both runs closed normally. They are diagnostic evidence, not passing acceptance
runs. The second contains `teleport-native-readback.txt` and the process-identity
checked, read-only inspection script. Original fixture saves/settings were not
modified. Positioning experiments and their inconclusive captures are retained.

## Manual cancellation regression (2026-10-21)

In the user-driven session
`build/companion-acceptance/artifacts/20261021-065553-219-SuitCompanion`, the user
confirmed normal arrival removal (A1), visible indoor pre-departure sealing (A2),
and animated removal after a completed seal. Looking away during sealing instead
snapped both helmets back to the stowed state. The logs show the early scene
cancellations without a removal scene; the old endpoint-only background check
accepted that result.

Commit `9e0a053` keeps the active scene and its prop/hair cues intact after aim
loss. Once it finishes, the existing vanilla observer reads the current
environment and requests ordinary removal. No inverse animation is queued in
advance, so re-aiming or actual exposure cannot leave a stale indoor removal.
A withdrawn scene does not retry after a weapon/menu/dialogue interruption;
a fresh departure request restores normal retry behavior.

For the cancellation fix, the releasedbg DLL builds and all **121 core test groups** pass. Coverage checks
pre/post-commit cancellation without presentation mutation, subsequent animated
removal, renewed aim, interrupted withdrawal, and critical exposure. The updated
`Run-Departure.ps1` checks original sealing scene handles after aim loss,
followed by ordinary removal and no repeated sealing. Its stagger-aware cases
below observe the player and companion during separate cancellation windows.

After Starfield stopped, the fixed DLL and symbols were deployed under the shared
runner lock at 03:12 EDT. Copied bytes were verified; DLL SHA-256 is
`726C01E5ED68792338A4881031893CDBA68E2888CE88B54F7852CAE11D1430BA`.
Receipt: `build/local-deployment/20261021-071248-departure-cancellation/deployment.json`.
The stronger background scenario and visual retest remain pending. The historical
results below apply to the earlier DLL, not to this cancellation fix.

## Companion motion spacing (2026-10-21)

After reporting that the near-simultaneous motions looked unnatural, the user
requested a larger stagger for both directions. Commit `8619319` replaces the
old 0.8-second removal-only gap with a fixed two-second gap for matching
automatic motions in breathable air. A held pose cannot extend the deadline.
Manual/instant requests and sealing in exposed or unknown air bypass it.

All **124 core test groups** pass and the releasedbg DLL builds. New coverage
checks both directions, cell/target isolation, safety/manual/instant bypasses,
queued departure cancellation and separation from the deferral timeout.
The background runners now check both departure and removal spacing, early
cancellation while Sarah is queued, and later cancellation while she is sealing.
PowerShell syntax validation passes; these updated scenarios have not run live.
After the shared testing slot was released, the verified DLL and symbols were
deployed at 03:53 EDT under the runner lock with no Starfield process. Source
and installed hashes match; DLL SHA-256 is
`084802E0243AEF348BA042C66AEF2BCC9AC2727CA14BABE01AE3060CF2EFCB5A`.
Receipt: `build/local-deployment/20261021-075330-companion-stagger/deployment.json`.
Only those two files were copied, with the previous files retained beside the
receipt. The game was not launched or controlled. Fresh background and visual
acceptance remain pending; the user is driving the manual retest.

## Earlier background validation

The native releasedbg build, regenerated Papyrus scripts and all 117 core test
groups pass. Four additional groups cover dwell/exposure confirmation, expired
and stale replies, bounded activation and cancellation ownership. Local DLL
deployment is verified independently of game acceptance.

`test/game/Run-Departure.ps1` exercises real reticle targeting, a locked exit,
both actors sealing before activation, look-away cancellation, cancellation
during sealing, Manual mode, real exposed travel and normal indoor return.
`Run-BreathableDeparture.ps1` separately requires a confirmed breathable result
at the Lodge exit, continued targeting and both actors remaining unsealed.
All eight departure groups and all 21 existing companion regressions pass on
the final native adapter. The copied exposed seed was reloaded before each
different runner. No foreground activation or desktop input was used.

| Runner | Passing groups |
|---|---:|
| Departure | 7 |
| Breathable departure | 1 |
| Held dialogue | 4 |
| Companion lifecycle | 8 |
| Follower / save-load | 9 |
| Total | **29** |

Final run: `build/companion-acceptance/artifacts/20261021-052056-559-SuitCompanion`,
01:20-01:38 EDT on 2026-10-21, Starfield 1.16.244.0. Owned PID `40940`, creation
FILETIME `134370336621445699`, harness session
`E1FBA544-FC5F-4157-8680-F5FEB1AE3105`. Normal window close returned exit code
zero; registered temporary MO2 directories were removed and the original save
and sidecar hashes remained unchanged. Settings were isolated to the run's
private values directory.

The final runtime code is commit `24b0f35`; later commits change only tests and
documentation. The run started at `d0422ab`, with the breathable-check slice
committed as `d78e8f4` before the existing regression runners. Built and deployed
DLL SHA-256 both equal
`3DC85F27EB857EA06A2F72CE7785B124D8AF06075609D24CDE16F815A3E4C23E`.
The regenerated/deployed departure PEX hash is
`116A7C1349B1E4625BF1DFEF17D165EBF3BFFDC21613BD76049C4B2D81E0E374`;
the native API PEX hash is
`E2836DA5B0D869C538E98DBC6BF2B67C620EAAB2E54982F8BBFD1A75CBB2746A`.
`payload.json`, individual runner results/logs, `acceptance-summary.json`,
`events.jsonl` and `temporary-mo2.json` retain the evidence.

The first-person departure captures establish the targeted exit and travelled
cells. A later third-person capture, `departure-both-helmets-indoor-portrait.png`,
shows both worn helmets indoors before activation with the Cydonia exit still
targeted. Native readbacks confirm sealed presentation in the breathable source
cell; Sarah was positioned beside the player for the portrait. An earlier
angle-only third-person attempt faced away from the exit, produced no target,
and is retained as inconclusive camera setup. Switching through first person
aligned the camera and preserved the real exit target in third person.

The other reviewed captures show held dialogue, both hip props after arrival
and save/load, native outfit restoration after release, and both worn helmets
outside after interrupted removal. Individual result files record occlusion
and camera limits. These are static endpoint and native lifecycle checks;
natural input, ship hatch coverage, continuous motion, audio and long sessions
remain separate acceptance. Cockpit travel and open ramps remain outside scope.
