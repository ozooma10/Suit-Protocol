# Game acceptance scripts

How to run each in-game scenario. Results of past runs live in the dated logs
under [docs/archive](../../docs/archive/README.md), not here.

## Harness

All `Run-*.ps1` scripts use `Harness.ps1`. Fixture preparation remains explicit:
`Test-Companion.ps1` owns companion/ship fixtures; `Test-Arrival.ps1` owns the
QASmoke arrival fixture. `-FixtureBackend Arrival` selects that backend without changing
the scenario's setup requirements. A running scenario holds the shared runner
lock continuously, including arrival commands and captures.

The common API is `Start-SuitCheck`, `Command`, `Since`, `Record`,
`Set-SuitCheckFailure`, and `Complete-SuitCheck`. `Since <line> -File <path>`
selects another log; `-Lines` returns individual lines. Completion records
`<HHmmssfff>-<check>.json` and `.log`, adds evidence, and releases the lease even
when cleanup or report writing fails. Per-helmet case reports remain separate.
Reports retain native outcomes and `visualReview` independently.

Run `pwsh -NoProfile -File test/HarnessTests.ps1` for offline lease/failure checks.
The shared harness has been parsed and tested offline; migrated game scenarios
still require live qualification.

## Console after quitting to the main menu

1. Load a disposable save wearing a helmet. Run `cgf "SuitProtocolNative.DebugDumpProtocol"`
   in the console and confirm a fresh `[ProtocolDump]` in `Suit Protocol.log`.
2. Quit to the main menu. Open the console there, run `help helmet 4`, then
   `cgf "SuitProtocolNative.DebugDumpProtocol"` and `cgf "SuitProtocolNative.ToggleManual"`.
   Close and reopen the console. The game should stay at the title screen with
   no new protocol dump or `[Command] ToggleManual ->` entry.
3. Reload the same save. Check for load reconciliation and verify that the
   menu-issued toggle and dump were discarded. Run the dump again in gameplay
   and confirm a fresh entry for the loaded player.

Use the game console for step 2. The background harness accepts console
commands only during loaded gameplay.

## Starborn suits

Run `Run-StarbornExclusion.ps1 -BenchDirectory <private companion bench>` in a
disposable QASmoke session. It checks that Astra and Venator stay equipped through
helmet hotkeys and automatic requests, with each vanilla helmet-hide preference.

## Performance

Start a fresh private companion fixture from a disposable exposed save with a carriable helmet. Supply `-Automatic -CandidateDll <exact DLL> -CandidateData <repo>/dist` to `tools/Test-Companion.ps1 -Action Start`. Use the workspace desktop watcher to launch that helper. Then run the following command from the project root.

```powershell
pwsh -NoProfile -File test/game/Run-Performance.ps1 -Label candidate -FirstPerson
```

The default run includes four 20-second steady windows, the first two-actor arrival, three warm equip/removal cycles and a populated Cydonia arrival. `-FirstPerson` adds a player first-person cycle while Sarah follows. The runner checks actor IDs, nonzero handles and route order. Each window must meet the recorded frame, mean, p99 and worst-tick limits. A scene callback also has to meet the worst-time limit even if it ran between ticks. Reports retain the raw dump, budget file, staged payload and process/thread measurements. The latter include all work in Starfield. Use `-BenchDirectory` with a nondefault private fixture and `-BudgetFile` for a hardware-specific budget.

To profile another acceptance scenario that uses `Start-SuitCheck`, set `SUIT_PROFILE_WINDOW` to `steady` or `transition` in that scenario's PowerShell process. Set `SUIT_PROFILE_ZONES` to a comma-separated list of required zone names. The harness opens and closes the measurement at frame boundaries while holding its scenario lease, retains a standalone JSON and raw log, and fails if any required work is missing or exceeds the selected window limits. For example, require `airlockPoll` during an outward airlock cycle or `sceneEvent` during a manual exposure test. `SUIT_PROFILE_BUDGETS` selects an alternate JSON budget file. Clear these variables after the run.

These focused cases extend the main benchmark.

- `Run-ManualExposure.ps1 -BenchDirectory <bench>` uses real Cydonia doors, checks the transition to vacuum and the response to a forced unseal, and restores Automatic mode.
- `Run-DeferredHelmetFit.ps1 -BenchDirectory <bench>` equips vanilla Ground Crew helmet `002392B4` in breathable air and requires a cold geometric match plus application of that result to the player's third-person scene. Use a fresh process with the male model and the shipped fit catalog. Require `runtimeFitSolve,sceneEvent` to capture both preparation and playback.
- `Run-FirstPersonReload.ps1 -BenchDirectory <bench>` saves in breathable air, interrupts an active first-person equip by reloading, and requires the saved state to settle and a replacement equip to commit and finish. Require `reconciliation,sceneEvent,firstPersonFade` to time the load and replacement scene. Add `-DuringFade` to wait for the first helmet's renderer binding and require its private model to be released before the interrupted scene commits.

To recheck a retained full benchmark, run `python tools/Summarize-Performance.py <report.json> --budgets test/performance-budgets.json --output <summary.json>`. For a single native dump, pass its log file and add `--window transition --require-zone <zone>`. The [offline benchmarks](../README.md#performance-budgets) measure the compute kernels independently.

The runner also checks the startup-to-first-reset log against the transition limits. It requires the one-time `initializeRuntime` zone and checks its separate 25 ms ceiling. The Ground Crew case has a 100 ms worker-latency target for that specific vanilla asset. While it runs, the frame drain keeps the existing placement until the completed correction can be applied between scenes and handoffs.

### Cold first equip

Start a fresh private automatic companion fixture with the exact candidate DLL and data directory. For the heavy installed case, pass `-HelmetMod 'Kellic - Bounty Hunter Veteran Outfit (Star Wars)' -HelmetPlugin Kellic.esm` to the fixture launcher. It enables the existing assets in the disposable profile and records their hashes. From the repository root, run each case once per game process.

```powershell
pwsh -NoProfile -File test/game/Run-ColdHelmetEquip.ps1 -Variant baseline -CaseName kellic
pwsh -NoProfile -File test/game/Run-ColdHelmetEquip.ps1 -Variant baseline -CaseName ground-crew
```

Repeat with fresh processes and `-Variant candidate`. Use the same save, case files, installed asset versions and camera. Each case resolves the live armor form and rejects previous use of the target asset in that process. A single profiler window runs from just before the inventory equip through fit publication and a completed player equip scene. The report records game-thread tick time, synchronous scene callbacks, and elapsed time until the fit is ready. The OS file cache can be warm on later launches. Baseline runs retain legitimate overruns. A candidate must stay strictly below the configured cold-equip ceiling.

Use a fresh game process and add `-ImmediateRequest` to the same case on both DLLs to test an animation requested at the moment of inventory equip. The candidate must record the request before the fit is ready and start the fitted scene after publication. The comparison reports these runs separately.

To compare matched repetitions, pass the completed scenario JSON files to `python tools/Compare-ColdHelmetEquip.py --before <baseline-files> --after <candidate-files> --output <comparison.json>`. The comparison checks DLL identities, distinct processes, seed, helmet assets, fit, budget and run counts. Its exit status also checks every candidate timing window.

## Ships, cockpits and airlocks

The airlock fixture reads the vanilla chamber and door states. Historical cockpit and recovery fault-injection scenarios below describe the pre-`84da1bd` build. Those scenarios require requalification against the current native interfaces before they can serve as release checks.

`Run-CompanionRecovery.ps1 -Check CleanupRoster|PendingSave|DelayedArrival|ExpiredArrival|PendingArrivalSave`
adds focused recovery checks to a private `-Automatic -CockpitCandidate` run.
The two arrival checks require `-Seat <observed pilot-seat ID>` and both actors
standing in the same landed ship cabin. They use the real Exit Ship event and
real exterior, with bounded unavailable follower reports injected only in a
`suit_test_hooks=y` build. They require unavailable roster evidence at the event
and timestamp recovery before/after the original five-second deadline. Both
also save/reload the arrival and reject replayed cockpit intent.
`PendingArrivalSave` uses the same seated fixture but saves while the real
arrival is still waiting for roster recovery, then reloads. It refuses to count
a save that completes after the original five-second window or after intent
was consumed. Loading must restore sealed ownership without replaying that
transient cockpit intent.
`PendingSave` starts in the cabin, dismisses an unloaded Sarah, saves/reloads,
then requires her cleanup to finish before Andreja can enroll. `CleanupRoster`
uses a real force-hide suit actor value conflict and a private cleanup-completion
delay; the same follower must remain suppressed after the roster returns.
Timing hooks reset on load and never ship in a production build. These checks
qualify injected fault timing and native state, not physical input or natural
loading duration. Results: [ship exit checks](../../docs/archive/SHIP_EXIT_CHECKS.md).

`Run-CockpitExit.ps1 -Seat <observed pilot-seat ID> -Companion` extends the
cockpit run with following-companion idle/Get Up, exposed arrival, return, and
waiting checks. Begin inside the landed Frontier with Sarah following and both
actors unsealed; use `SuitProtocolShipTest.Board` from the Chawla seed. The final
run used normal follower travel without companion placement. The waiting check
ends outside with Sarah still inside. This requires `suit_test_hooks=y` and the
private `-Automatic -CockpitCandidate` helper; never deploy the test-hook DLL.

`Run-CockpitSafeExit.ps1 -Seat <observed pilot-seat ID> -Check Breathable|Docked`
checks both actors' seated idle and real travel without sealing. Prepare while
inside the Frontier using `SuitProtocolShipDestinationTest.LandNewAtlantis`.
`SuitProtocolShipDestinationTest.DockTheEye` first loads the station's own
encounter and establishes docking. Return to the observed Frontier seat with
native `player.moveto <seat ID>` and inspect the ship sample before running.
These helpers use vanilla quest travel and
`InstantDock` against records identified in the installed master; they do not
override Suit Protocol's environment. The breathable check requires a positive
BREATHABLE marker, and the docked check requires real docked/not-landed state
and arrival in the Eye interior. Test scripts never ship in production.

`Run-SafeShipHatch.ps1 -Door <observed hatch> -ExpectedCell <observed destination>`
checks real breathable/docked hatch travel with both actors. It verifies the
current ship is the home ship, the actual teleport destination is accessible,
and the companion starts loaded in the same cabin. `-Reload` saves/loads on
both sides and checks ownership.

Use `SuitProtocolShipTest.DockingDoors` to survey the vanilla docking-door
collection, rather than selecting an ordinary interior door. After cockpit
travel and `player.moveto`, inspect furniture occupancy and use native Get Up
if needed before a hatch check. `CreateRazorleaf` creates a second disposable
hull; its new-home-ship notice must be observed and acknowledged before waiting
for the script's final sample. All fixtures and notices remain in the copied save.
Create it while the New Atlantis landing site is loaded. Inspect its generated
exterior hatch and unlock only that disposable reference if it retains the
template's quest lock. The cockpit runner accepts any verified current home
ship; both ship runners convert dynamic form IDs to signed Papyrus integers.

For vanilla airlocks, start the private helper with `-Automatic -AirlockCandidate`
and the explicit cloned-save seed, candidate DLL and data directory. That stages the supplied DLL and
the airlock/native scripts in the owned harness mod; it does not
replace the production install. Then run `Run-Airlock.ps1 -Check Prepare`,
`-Check Cycle`, and `-Check OutsideChamber`. Preparation uses the Luna relay
airlock, unlocks its two quest-locked doors in the disposable world, and disables
Sarah there to isolate player behavior. The runner observes real vanilla door
cycles, trigger occupancy, inside-airlock evidence, and protocol transitions.
It uses background native commands and scripted placement, not physical input.
Stop with `Test-Companion.ps1 -Action Stop` to retain evidence and clean the
owned profile/mods. Never save or copy this disposable state back to the seed.

For companion acceptance, use a fresh run and pass `-Companion` to each check:
`Prepare`, `Cycle`, `CompanionBehind`, then `CompanionWaiting`. Preparation keeps
Sarah enabled, automatically enrolled, and restrained in the chamber to prevent
AI door activation. The checks require independent scenes with at least a
two-second stagger, removal on return, no anticipation when behind the chamber,
and release/no owned animation when told to wait. They restore chamber placement
or following after each negative case; close without saving to discard all
fixture-only restraint and placement. Design and results:
[airlock cycles](../../docs/AIRLOCK_CYCLES.md).

For the landed Frontier, start with `-Automatic -AirlockCandidate` as above.
`SuitProtocolShipTest.Sample` identifies the actual
home ship and its exterior load doors; `Board` enters through the single real
hatch. Earlier results: [ship checks](../../docs/archive/SHIP_EXIT_CHECKS.md).

For cockpit checks, build the test-hook DLL from the repository root in PowerShell.
Git Bash can select MinGW when rebuilding spdlog. If the build runs out of PCH
memory, pass `-j 4` to `xmake build`.

```powershell
xmake f -c -m releasedbg -o build/local-20261020 --suit_test_hooks=y
xmake build -y "Suit Protocol"
```

After the build succeeds, set `$chawlaSave` to the path of the Chawla fixture save
and pass the DLL from that build to the private helper.

```powershell
$candidateDll = 'build/local-20261020/windows/x64/releasedbg/Suit Protocol.dll'
.\tools\Test-Companion.ps1 -Action Start -Automatic -CockpitCandidate -FixtureSave $chawlaSave -CandidateDll $candidateDll
```

Set `bAlwaysActive:General` to 1 through the background channel, disable Sarah to
isolate the player, and call `SuitProtocolShipTest.Board`. Survey the current
interior with `SuitProtocolCockpitTest.Dispatch 0`; the pilot chair has base
`00005A98`. Pass its actual reference ID to
`Run-CockpitExit.ps1 -Seat <decimal form ID>`. The helper seats with vanilla
`Actor.MoveToFurniture` and dispatches native Get Up/Exit Ship events only while
TakeoffMenu is open. It checks idle, Get Up, exposed exit without a late helmet
scene, and return/removal. Test natives are absent from the normal build; reset
`--suit_test_hooks=n` before building/deploying. The deploy target rejects test
builds. These tests do not exercise a physical keyboard/controller button.

## Helmet variants and female fixture

`Run-HelmetReattachments.ps1` runs after the companion regression in its owned
QASmoke fixture. It gives the player and Sarah different measured helmets from
`helmet-fit-cases.json`: Constellation, Cydonia, Deimos and broken Constellation.
Each pair completes removal, stow, equip and a countermand while both helmets
are held. Exact fit-cue counts are checked by scene handle, actor and fit ID,
including all stage reattachments. The final player checks cover the external
policy removal route and two complete diagnostic holds. `-FirstPairs 1` repeats
the first pair and those final checks without repeating the entire matrix.

The runner preserves the observed camera and captures normal-speed motion;
inspect framing before starting. If an idle orbit/pitch has made the frame
unusable, reload the copied seed and return to QASmoke before repeating captures.
Native state and fit counts do not establish rendered placement. Failed setup
attempts retain their reports. The supplied form IDs were resolved through
the local base master's ARMO/ARMA records and the measured fit table.

`Run-HelmetVariants.ps1` exercises an explicit JSON array of `formId`, `editorId`
and verified male `fit` IDs. It refuses Mark I. Use the local survey manifest and
`authoring/helmet-model-fits.json` to build that list; an EditorID must map to
exactly one base-game armor record. Start a disposable session with
`tools/Test-Arrival.ps1`, then run the scenario with `-CasesPath`, optional
`-Skip`/`-Count`, `-Sex male|female`, and `-Automatic` for vanilla-preference
driven cycles. The default exercises the manual removal/hold/stow/equip route.

An idle orbit/zoom can invalidate visual comparisons. The private profile's
`[Camera] bDisableAutoVanityMode=1` alone did not suppress it reliably. Through
the native mailbox, set `cgf "Utility.SetINIBool" "bDisableAutoVanityMode:Camera" true`,
then `cgf "Game.ForceThirdPerson"`. Establish the camera at player Z angle 60,
wait one second, and issue unfrozen `tfc` once. Set player Z angle 240 and inspect
a capture. `-FrontAngle`/`-StowAngle` allow different observed framing.
Do not toggle it blindly between cases or use `tfc 1`, which freezes gameplay.
The script records fresh endpoint dumps, fit selection, material calls, captures
and native session state for each armor. A `pause-helmet-sweep` file in the run
directory stops it between cases. Existing per-case evidence is never replaced.
Use `-Tag` to retain a separate repeat and `-CaptureSettleSeconds` to inspect a
later hip frame. Automatic observations must show preference exactly 1; the
runner rejects a non-boolean stimulus instead of treating its capture as valid.
Use `setav`, not `forceav`: a permanent AV modifier can produce preference 2
when the plugin changes the base value. Reload the pinned save if that occurred.
The runner unequips the requested form before each case so same-form repeats
must rebuild and recolor their own hip clone. It checks the actual world scale
after stow, in addition to the local visibility flag.

For female runs, compile `HelmetVariantFixture.psc` by script name with its
directory and extracted Papyrus sources in the import path. Stage the PEX only
in the owned test output mod while the game is closed. Enable Papyrus logging
and tracing only in the private profile, preserving the prior INI. Invoke
`cgf "HelmetVariantFixture.RecordSex" "<label>"` before and after changing the
disposable fixture. Its user log records native `ActorBase.GetSex()` (0 male,
1 female). After observing 1, preserve the log and write `female-fixture.json`
in the current run with `observedSex: 1` and the observed native `sessionId`.
The scenario checks that evidence belongs to the current session.

Female runs now expect the native selector to return a verified model pair and
both fitted scenes to apply materials. `-ExpectUnfittedFemale` is only for
checking an unfitted female model: Automatic must swap instantly; Manual may
use the uncorrected animation. A passing state test still
requires separate rendered geometry/material review.

`Run-HelmetVisibility.ps1 -CasesPath <representatives.json> -Sex female|male`
uses explicit instant script requests to isolate clone visibility.
It shows and hides the same clone twice per armor, verifies full/tiny world
scales, captures both visible endpoints, and rejects any animation start or
runtime error. It does not change Settings values or establish automatic
animation behavior; `Run-HelmetVariants.ps1 -Automatic` covers that path.

Remove the exact staged helper after the owned game exits, verify its hash
against the staging receipt, and restore both private profile INIs.

## Deferral scenarios

These files drive real game behavior through the canonical harness console
mailbox. They do not use keyboard, mouse, console UI, or focus commands.
Read `C:\Modding\Starfield\OSF Test Harness\AGENTS.md` and `BACKGROUND.md`
before running. Coordinate the shared local test slot first.

Use PowerShell 7. Build the current DLL/core tests as described in the root
README. `tools/Test-Arrival.ps1` owns the separate **Suit Protocol Arrival
Testing** MO2 profile, private Settings values, per-run save directory, and
PID/creation-time handshake. Prepare it once with `-Action Prepare`; inspect
existing private state instead of recreating it. A fresh start restores the
pinned QASmoke save with the fitted Constellation helmet and Automatic mode.

Compile the test helper into a build directory, with OSF's public Papyrus API:

```powershell
$sourceDir = Join-Path $PWD 'test\game'
$outDir = Join-Path $PWD 'build\deferral-acceptance\Scripts'
New-Item -ItemType Directory -Force $outDir | Out-Null
$compiler = 'C:\Program Files (x86)\Steam\steamapps\common\Starfield\Tools\Papyrus Compiler\PapyrusCompiler.exe'
$imports = "$sourceDir;C:\Modding\Starfield\OSF Animation\dist\Scripts\Source;C:\Modding\Starfield\PapyrusSource"
& $compiler $sourceDir "-i=$imports" "-o=$outDir" '-f=C:\Modding\Starfield\PapyrusSource\Starfield_Papyrus_Flags.flg' -all
```

With Starfield closed, stage only `SuitProtocolAcceptance.pex` into the owned
`Suit Protocol Arrival - Output\Scripts` mod. Record its exact destination and
SHA-256 in `build/deferral-acceptance/helper-manifest.json`; refuse to overwrite
an unrelated file. Never install this helper in the production payload.

```powershell
.\tools\Test-Arrival.ps1 -Action Start -DeployBuild
.\test\game\Run-Deferrals.ps1
```

The scenario requires a fresh loaded QASmoke fixture and zero fallback count.
It records `<stamp>-deferral-results.json`, timestamped protocol observations, its own
source, and three background captures in the current run's artifact directory.
It verifies weapon deferral, holster recovery, the five-second timeout, competing
OSF scene recovery, a post-head-cue manual countermand, area override reset, and
unfitted-helmet fallback. Inspect the captures and final log as well as assertions.
Record the helper/build manifests and owned launcher identity alongside them.

Afterward, use `Test-Arrival.ps1 -Action Stop -Outcome passed|failed|blocked`
with a scoped result message. Retain failed runs. Once the recorded game has
stopped, verify the helper destination is inside the private output mod and its
hash still matches the manifest, then remove only that test helper. Confirm the
owned launcher exited and release the shared test slot. A harness stop does not
establish graceful in-game quit.

Preference changes are controlled policy stimuli, not natural arrival tests.
Do not simulate a deferred reversal by writing zero to B120B while Suit already
owns zero: that is the same presentation value and does not change the stored
preference.
Actual door reversal, physical hotkey dispatch, locomotion, and continuous visual
quality remain separate acceptance checks.

## Actual Cydonia door reversal

`Run-DoorReversal.ps1` starts from a fresh QASmoke session with the same private
helper staged. It prepares Cydonia, exits through `002B3BC7`, draws the Eon, and
enters through `002DC7E0`. After observing pending removal it immediately
activates the exit door, checks the exposed endpoint, holsters, waits longer
than the configured timeout, and returns inside to verify normal removal.
The hiding preference is enabled once during setup and left unchanged during
all door traversals. It records separate `door-reversal-*` evidence.

```powershell
.\tools\Test-Arrival.ps1 -Action Start
.\test\game\Run-DoorReversal.ps1 -ExpectedTimeoutSeconds 5
```

The parameter verifies the loaded setting; it does not change the setting.
The scenario waits for the arrival fade to finish before asserting the weapon
blocker, then immediately reverses. It also checks that the return logs contain
the `LOADING` presentation guard, no instant fallback, and no logged unseal;
`door-return-transit.json` records the elapsed time and the relevant log interval.
Use the built-in five-second timeout; raising the wait is not a valid way to
pass this test.
Use the same owned-session stop, helper cleanup, and slot release procedure above.

## Companion regression

With Starfield normally stopped, `tools/Test-Companion.ps1 -Action Start
-FixtureSave <explicit-save.sfs>` copies the prepared save and its sidecars into
a registered private MO2 session. `test/game/Run-Companion.ps1` then uses the
native mailbox and screenshots to exercise the Sarah fixture (reference
`00005986`, equipped NPC Constellation helmet `00104632`) from its exposed
starting location. Do not run it against an ordinary gameplay session.

The scenario checks exposed refusal, the indoor worn/held/stowed cycle,
overlapping player/companion scenes, release during motion, a save/load during
motion, equipment interruption, and external/force-hide suit changes. It moves
only the disposable fixture to QASmoke and restores Sarah's original helmet and
native outfit visibility before finishing. `<stamp>-companion-regression.json` records
state checks separately from screenshot review; a successful command receipt is
not a visual pass. It also verifies the source save and sidecar hashes.
Removal and replacement each retain a 16-frame WGC sequence and its actual frame
timestamps for worn/held handoff inspection. The capture interval is a minimum
spacing, not a guaranteed frame rate or proof about every rendered frame.

Finish with `tools/Test-Companion.ps1 -Action Finish -Outcome passed|failed` after
reviewing the captures, or use `-Action Stop` to request normal window close,
verify process exit and exit code zero, and finish. A timeout leaves the session
intact instead of force-closing it. Registered temporary MO2 directories are
cleaned only after that game exits. Failed runs retain their evidence.

For automatic enrollment, start the same helper with `-Automatic`, then run
`test/game/Run-Follower.ps1`. It stages test Settings with a private values
directory and confirms that path in the live log before changing the fixture.
The scenario covers active enrollment, breathable arrival and stagger timing,
waiting/resume, independence from player environment overrides, automatic
save/load ownership, dismissal and explicit release suppression. The party check
adds Andreja alongside Sarah, asks Sarah to wait, reloads both bindings and
dismisses Andreja while Sarah continues following. The private Papyrus helper
uses vanilla role/command APIs; it never ships in the production mod.
`<stamp>-follower-regression.json` separates state results from visual review. Use the
same owned-session Stop and cleanup procedure above.

To exercise The Gang's All Here, start the companion fixture with `-Automatic
-GangsAllHere`, the disposable fixture save, and the candidate DLL and data.
The switch enables the installed mod and its ESM in the private profile.
Run `test/game/Run-GangsAllHere.ps1` and stop the fixture afterward. The
scenario checks the loaded ESM and follower roster in Papyrus, records both
actors' helmet scenes on the Cydonia–Mars round trip, and checks manual
toggles, waiting, save/load and dismissal with Sarah and Andreja. In first
person it reverses both motions after their handoff and checks the opposite
idle's completion handle. It also moves Andreja to the unloaded Lodge while
she remains active, waits past the roster recovery window, verifies Sarah's
uninterrupted helmet removal, and brings Andreja back.

`Run-SimplifiedSettings.ps1 -Interactive` checks the five-control menu with real
keyboard input after `Run-Follower.ps1` leaves the private automatic fixture in
QASmoke. It exercises settings changes, hotkey editors, animated toggle/hold
actions, the exposure guard and default restoration. It may focus the owned game
window. It temporarily binds the hold action and records a controls backup
manifest in the run directory. After stopping the game normally, restore that
manifest's original `ControlMap_Custom.txt` bytes and verify its SHA-256; do not
restore while the game is running. Earlier results:
[settings audit](../../docs/archive/SETTINGS_AUDIT.md).

`Run-CompanionLifecycle.ps1` extends the automatic fixture with real actor-3D
unloading (Sarah moves to a distant cell while retaining her follower role),
dismissal/replacement while unloaded, settings changes during removal, toggling
support while unloaded, and Cydonia's actual load doors. Door checks require
companion animation starts without releasing/rebinding the session, reverse
during removal, and verify no late unseal outside. Actor placement uses native
commands; these checks do not establish natural follower pathfinding acceptance.
Run it from the original exposed seed in a fresh `-Automatic` session. Reload
that copied seed before running `Run-Follower.ps1` in the same session. The
extended runner retains timestamped results, logs and captures for each attempt.

`Run-HeldDialogue.ps1` starts from the original exposed `-Automatic` seed and
opens real Sarah dialogue using native activation. It checks an already-held
helmet across a six-second conversation, resumed stow, refusal to start removal
inside dialogue, and independent player ownership when Sarah is released.
Dialogue open/close is observed through fresh native availability diagnostics;
the harness status lists selected menus and omits `DialogueMenu`. The runner
uses `Game.RequestDialogueExit`, with no desktop input, and retains timestamped
results/captures for separate visual review.

## History

The retired hair compression runners and probes live in Git history at commit
`8b962df`, together with the compression build they require. The retired
walk-up door sealing runners, approach probe and design note live at `d389cc9`.
