# Simplification and performance review

## Implementation follow-up (2026-10-22)

Work was applied in separate validated commits on `oz/simplification-review`.
The original findings below are retained as the review baseline. The subsequent
[unreleased-format cleanup](SETTINGS_AUDIT.md) supersedes compatibility retention
in this review, including B5 retired-key diagnostics and B9 API wrappers.

Final validation: 159 C++ tests, 10 Python tests, offline PowerShell harness
checks, generated-fit parity for all 19 rows, Python compilation, and both
production and private test-hook DLL builds pass. Independent native-rig checks
confirmed bind transforms and subset/full FK parity across 97 bones. Production
build configuration is restored. No game deployment or live visual acceptance
was performed.

- A1/A2: cache completed equipped-model fit lookups; resolve explicit profiles
  lazily; retain menu names and pass the sampled loading state through actor ticks.
- A4, A6 (renderer keys/engine API), B7 (hair cleanup): retain the face node while
  it still belongs to the current root, reuse snapshot storage, resolve renderer
  foreign-key rows once, cache the engine API, and centralize hair cleanup.
- Baseline Python fit-generation parity issue resolved by the D-series changes
  below: stable native float32 serialization replaces double-precision text.
- B5: resolve the hide-preference actor value by the same vanilla form ID that
  initialization validates; retire and report the obsolete configuration key.
  The shipped settings and migration assertions now cover its removal. Core
  tests and the production DLL build pass.
- B6/B7/B8: share protocol abandonment, exterior classification, observed helmet
  state, stow retry resets, and lowercase hair matching; remove the temporary
  notification string and unused PCH include; glob the core test sources.
  The core suite and production build pass with the existing cleanup assertions.
- B1/B4, A6 (command timestamps): dispatch through typed handlers after one
  lifecycle gate, retain settings/diagnostic/load/generation exceptions, and use
  one post-queue timestamp. Private fixture commands, state, native actions and
  Papyrus bindings now live in `RuntimeServiceTestHooks.*`. Core tests and both
  production and test-hook DLL builds pass; production configuration is restored.
- A3/B2/B3: share per-actor activity, interruption, policy observation, anticipation
  and protocol context in `ActorFrame`, while retaining player/companion phase
  ordering. Scope root samples to a frame and invalidate around native mutations;
  sample actor/cell once and reuse the final status for stagger/fallback reporting.
  Companion settings now come from its runtime. Model-fit caching also recognizes
  sex changes. Production DLL and core suite pass; rendered behavior remains a
  live acceptance check.

- D1–D6: shared lazy native-tool loading, FK, prepared sparse tracks, WXYZ math,
  contact validation, paths, hashes, converter loading, and Blender selection.
  Clearance FK visits only required bone ancestry. All six CLI help commands,
  ten offline Python tests, and the synthetic fit survey pass. Native float32
  serialization fixes baseline generation parity; only eight numerical-zero
  values changed (maximum 1.8e-16). Private clip/mesh inputs are absent, so full
  regeneration and visual acceptance remain unverified. Historical cue sidecars
  are explicitly documented as unconsumed, as requested by D6.

- C1–C4: runners share log marks/tails, complete dumps, state/cell waits,
  automatic-fixture preambles, source capture, observation evidence, nonempty
  save/sidecar checks, fixture hashes, ship samples, clearance, trajectories,
  scene gaps, form-ID conversion and helmet case validation. Companion captures
  now require an explicit final marker (the follower/presentation lines were
  both early); use the updated DLL with these runners. Removed 150 ms diagnostic
  spam during trajectories. Papyrus fixture compilation uses one table/loop;
  harness and candidate paths are configurable; arrival payload and archive
  stage checks are deduplicated. Preserve scenario-specific capture/cleanup and
  the airlock's explicit 1.95 s timing tolerance. Offline lifecycle, parsing,
  polling, markers, save and rollover tests pass; core suite and DLL build pass.
  No private game fixture or package deployment was performed.

- E1–E7: shared reconciled fixtures and completion helpers, reason-aware request
  construction, five parameterized test pairs, self-registration, cached scene/
  schema/source data, shared schema/scene queries and a stage-layout table.
  Brace-aware source extraction handles strings, raw strings and comments;
  membership contracts are table-driven while order-sensitive guards remain
  explicit. Flattened all 1,024 save interleavings, named cleanup paths and case
  diagnostics, clarified positional contexts and combat-calm names, and connected
  the transit test to its deferral input. The suite passes. E2's proposed omission
  of priority was incorrect: `Request` defaults to Medium. `RequestFor` preserves
  reason-derived priorities and the deliberate VeryLow exception stays explicit.
  Keep the E7 Python-constant pin and single translation unit: changing historical
  authoring configuration was flagged only, and the suite still builds in ~6 s.
  Keep the cockpit recovery integration assertions: they test the recovered
  roster path in addition to the standalone instant-seal unit test.

- A5/A6, B7 remaining runtime items: added `departureScan`/`ownedRigSync`
  profiling, bounded allocation-free snapshot membership and `ZoneDelta`;
  reuse validated child headers before mutation, with fresh postcondition reads.
  Snapshot header/copy still share one SEH boundary. Consolidated diagnostic
  timestamps; frame-drain/event timing and mandatory fresh loading checks remain.
- A5 and A6 rig-index caching are deferred pending live measurements and a
  reliable invalidation contract. Caching only unlocked doors misses later
  unlocks; retaining positions misses moves. A verified cached rig entry does
  not prove uniqueness after an in-place map rebuild. Preserve these checks.
  The review itself marks vanilla presentation polling and profiler clocks as
  observations requiring no change; both remain.
- B9: superseded by the unreleased-format cleanup. The five unused compatibility
  natives and their command plumbing were removed; the current script was recompiled.
- F: preserve `.claude/worktrees/vigilant-bouman-aa42a4`. It is clean, but
  `git merge-base --is-ancestor` fails and `git cherry` reports the unique
  `1d191d0` commit; the review's merged-branch condition is not met.

All findings now have an implementation or an explicit conditional disposition.
Offline tests and both DLL configurations are the validation boundary; live game
timing, appearance, private clip regeneration and release packaging need their
normal acceptance environments. No game files were deployed.

Reviewed 2026-10-22 at master `2c23b29`. Identify-only: nothing in the tree was
changed. Each item names the files and lines to look at, what is there, what
the simpler or faster form would be, and how confident the finding is. Items
the project documents as deliberate (DEVELOPMENT.md engine-integration
constraints) were checked and are listed at the end as kept, not as findings.

Method: the core runtime (`RuntimeService`, `Protocol`, `Core/*`) was read
directly; the integration layer, the C++ test suite, the PowerShell harness and
the Python authoring tools were each reviewed in a separate pass and every item
below that came from one of those passes was re-verified against the code
before inclusion.

## Priority summary

The runtime is already lean on the idle tick (measured 0.012-0.015 ms). The
real wins are a handful of repeated per-tick lookups that can be resolved once,
and a large amount of duplicated vocabulary in the test harness and authoring
scripts. In order of payoff for effort:

1. Cache the equipped-model fit next to the equipped-helmet cache (A1).
2. Stop constructing `BSFixedString` menu names every tick; pass `loading`
   into `TransitionBlocker` (A2).
3. Add six shared helpers to `test/game/Harness.ps1` and reimplement `Since`
   on `ReadAllLines` (C1, C2, C3).
4. Create one shared `authoring/af_motion.py` for the six AF-motion scripts
   and fix the per-user hard-coded converter path (D1, D2).
5. Collapse the `DrainCommands` visitor into per-command handlers with one
   staleness gate (B1).
6. Retire the `integration.hideHelmetActorValue` setting (B5).
7. Move the `SUIT_PROTOCOL_TEST_HOOKS` code out of the production files (B4).

## A. Runtime hot path (performance)

### A1. `ResolveEquippedModelFit()` is recomputed on every call

[StarfieldRuntime.cpp:759](../../src/Integration/StarfieldRuntime.cpp:759)
(`EquippedHelmetFitted`), [:768](../../src/Integration/StarfieldRuntime.cpp:768)
(`ResolveEquippedModelFit`).

Each call does a profile map lookup, then for every armor addon calls the
sex-aware worn-model selector and `FindHelmetModelFit`, which linearly scans
the 19-entry table doing case-folded path compares on both ground and worn
paths ([HelmetModelFits.cpp:47](../../src/Core/HelmetModelFits.cpp:47)). It runs:

- every frame for a bound companion
  ([CompanionSession.cpp:49](../../src/Integration/CompanionSession.cpp:49));
- every frame for the player while an automatic request is pending and not
  active ([RuntimeService.cpp:1018](../../src/RuntimeService.cpp:1018)), which
  is the whole clean-moment wait and any door-transit hold;
- on every handoff-settle tick via `ApplyProxyTransform`
  ([:1078](../../src/Integration/StarfieldRuntime.cpp:1078)).

`EquippedHelmetFitted` also evaluates it eagerly even when an explicit profile
would short-circuit (`HasFittedProfile` takes the result as a bool argument).

Change: add `mutable std::optional<const HelmetModelFit*> m_equippedModelFit`,
fill it in `ResolveEquippedModelFit`, clear it in `InvalidateEquippedHelmet()`
and after a profile reload. Compute the `HasFittedProfile` argument lazily.
Impact: removes one native call plus up to ~38 string compares per addon from
every companion tick and from the player's deferral window. Confidence: high.

### A2. Menu-name lookups build a `BSFixedString` up to six times per actor per tick

[StarfieldRuntime.cpp:135](../../src/Integration/StarfieldRuntime.cpp:135)
(`IsMenuOpen`), used at [:536](../../src/Integration/StarfieldRuntime.cpp:536)
(`IsLoading`, "LoadingMenu"), [:562](../../src/Integration/StarfieldRuntime.cpp:562),
[:564](../../src/Integration/StarfieldRuntime.cpp:564),
[:582](../../src/Integration/StarfieldRuntime.cpp:582) (`TransitionBlocker`).

Each `RE::BSFixedString(name)` is a string-pool hash plus lock. `SampleFrame`
calls `IsLoading()` and `TransitionBlocker` calls it again in the same tick, so
"LoadingMenu" is looked up twice; a companion repeats all of it.

Change: make the five names `static const RE::BSFixedString` and pass the
per-tick `loading` result into `TransitionBlocker`. Impact: 6-11 pool lookups
removed from the always-on idle path. Confidence: high.

### A3. `ResolveActorRoot()` takes the `loadedData` read lock two or three times per tick

[StarfieldRuntime.cpp:795](../../src/Integration/StarfieldRuntime.cpp:795). Per-tick
callers: `TransitionBlocker` (:562), `TickProxyMaintenance` (:1384 region),
`ActorLoaded()` for the companion, and `TickHairVisibility` while fading.

Change: resolve the root once at the top of the tick and pass it in, or memoize
per frame. Impact: 2-3 reader-lock acquisitions per actor per tick. Confidence:
high.

### A4. Hair fade re-finds the face node by name every fading tick

[HairVisibility.cpp:175-178](../../src/Integration/HairVisibility.cpp:175):
`m_root->GetObjectByName(RE::BSFixedString("BSFaceGenNiNodeSkinned"))` is a pool
lookup plus a recursive name search, every tick during the 0.3-0.45 s fades.
The face node is stable while `m_root` is unchanged. The next lines also
allocate a fresh `std::vector` snapshot per tick.

Change: retain the face node as a `NiPointer` keyed to `m_root`, re-search only
on miss; keep one static `BSFixedString`; reuse a member scratch vector.
Impact: removes the `hairLookup` zone cost from fade ticks. Confidence: high.

### A5. `DepartureTarget()` walks every reference in the cell five times a second

[RuntimeService.cpp:808-833](../../src/RuntimeService.cpp:808), driven by
[ObserveDeparture:899](../../src/RuntimeService.cpp:899) every 0.2 s whenever
Automatic, departure anticipation and `CanHideHelmet()` hold (every breathable
interior). `ForEachReference` visits all refs doing base-form, door, distance
and extra-data checks. Teleport doors are static references, so the door set
and positions per cell do not change between scans.

Change: on cell identity change, collect the cell's unlocked teleport doors once
(form ID + position); per scan compute distance over that short list and
re-check lock state only on the chosen candidate. Impact: scan becomes
O(doors) instead of O(refs). This is unmeasured and below the 4 ms spike
threshold; measure in a large interior before deciding. Confidence: medium.

### A6. Lesser per-frame items

- `RefreshHelmetPresentation`
  ([:829](../../src/Integration/StarfieldRuntime.cpp:829)) is unthrottled: two
  guarded AV reads, two native condition evaluations and two persistence
  mutex round-trips per actor per tick. It is the "vanilla decides" signal and
  is already measured cheap; listed so the cost is known, not as a change.
- `HairModelFade::ReadForeignKeys`
  ([HairModelFade.cpp:110-114](../../src/Integration/HairModelFade.cpp:110))
  resolves storage and row twice to read one u64; called per target per
  fading tick, before and after the write. One row resolve, two `U32` reads.
- `CollectObjects` ([SceneGraph.cpp:329](../../src/Util/SceneGraph.cpp:329))
  rejects duplicates with `any_of` over everything collected so far, O(n^2)
  up to the 512 cap. Today's roots are small; latent, not measured.
- `SyncOwnedRigLocal` ([SceneGraph.cpp:464](../../src/Util/SceneGraph.cpp:464))
  linearly scans the actor's rig node map on every owned-visual update, which
  runs each handoff-settle tick. Remember the matched index and verify it
  first; keep the uniqueness check on the fallback path.
- `SceneSpeed`/`SetSceneSpeed`
  ([:539-553](../../src/Integration/StarfieldRuntime.cpp:539)) call
  `OSF::API::RequestEngineAPI()` on every use (it does `GetModuleHandleW` +
  `GetProcAddress` each time); `SetSceneSpeed` calls it twice. Rare path
  (dialogue hold); cache the pointer beside `m_osf`.
- `FrameProfiler::Scope` is always on and reads the clock twice per zone,
  ~16-20 QPC calls per tick. Under 1 us; no change needed, but there is no
  cheap off switch.
- `NowSeconds()` is read 28 times in `RuntimeService.cpp`
  ([RuntimeService.cpp](../../src/RuntimeService.cpp)), including inside
  `DrainCommands` branches and `HandleActivation`, rather than threading the
  tick timestamp through. The comment at :330-333 explains why the companion
  tick samples after the drain; the rest can take the frame's `nowSeconds`.
  Cost is trivial; the gain is consistency.

## B. Runtime structure (simplification)

### B1. `DrainCommands` is a 190-line `if constexpr` visitor with the staleness gate repeated per branch

[RuntimeService.cpp:402-593](../../src/RuntimeService.cpp:402). `current` is
computed once, then each of ~12 branches re-checks it with its own near-identical
"discarded stale or lifecycle-blocked ..." log line (:423, :426, :581, :589).
The test-hook branches interleave with production ones.

Change: compute `current` once, drop non-current gameplay commands in one place
with one log line (keeping the documented exceptions: diagnostics, load
reconciliation, environment reports stamped by generation), then
`std::visit([&](auto& v) { Handle(v); }, ...)` with one `Handle` overload per
command type. Impact: the function becomes a dispatcher; each handler is
testable and the production/test split is per overload. Confidence: high.

### B2. Repeated state reads inside one tick

[RuntimeService.cpp:191-339](../../src/RuntimeService.cpp:191): `GetStatus()`
is called seven times per tick (status copies two `optional<Request>`),
`RE::PlayerCharacter::GetSingleton()` twice, and the current cell is derived
three ways (`player->parentCell->formID` at :261 and :328,
`m_evidence.Identity().cellFormID` elsewhere). Two separate `if (loading)`
branches (:253, :325) each fetch the player.

Change: hoist `player`, `playerCell` and one `status` refresh helper to the
top of `Tick`; merge the two loading branches. Impact: clarity; the cost is
negligible. Confidence: high.

### B3. Player tick and companion tick are two hand-maintained copies of the per-actor frame

[RuntimeService.cpp:252-323](../../src/RuntimeService.cpp:252) and
[CompanionSession.cpp:44-136](../../src/Integration/CompanionSession.cpp:44) both
do: refresh presentation, `TransitionBlocker` then `Interrupt` when active,
combat/motion tracker updates, anticipation submit/cancel, vanilla observer,
`AutomaticDeferral`, `MaintainHelmetPresentation`, `TickProxyMaintenance`, the
`Context{...}` build, `TickHairVisibility`. `CompanionSession` also carries its
own copies of `manualStyle`, `automaticStyle` and `combatUnsealHoldSeconds`
([CompanionSession.h:45-47](../../src/Integration/CompanionSession.h:45)) that
`m_runtime.m_settings` already holds.

Change: an `ActorFrame` (runtime + protocol + observer + trackers + "tick one
actor with these inputs") used by both, with the player-only departure,
airlock, cockpit and command layers kept in `RuntimeService` around it. This
is a design-level refactor: the player path has ordering constraints (commands
drained before proxy maintenance; departure before policy observation) that
must be preserved. Do it after B1/B2, not before. Confidence: medium.

### B4. ~235 lines of `#ifdef SUIT_PROTOCOL_TEST_HOOKS` live inside production files

`RuntimeService.cpp` 147 lines, `RuntimeService.h` 30, `CockpitExit.cpp` 36,
`Papyrus.cpp` 19, `CompanionSession.cpp` 5. Five command types, five queue
methods, two tick methods and eight members exist only for the in-game
fixtures.

Change: a `RuntimeServiceTestHooks` (or `TestFixtures`) translation unit that
owns the test commands and ticks, with two or three narrow hook points in
`RuntimeService`. Impact: the production tick reads without interleaved test
branches; the deploy guard in `xmake.lua` stays. Confidence: high.

### B5. `integration.hideHelmetActorValue` is a configuration knob with no valid non-default

`src/Config.h:15` (since removed), `src/Config.cpp:46` (since removed),
[StarfieldRuntime.cpp:303-321](../../src/Integration/StarfieldRuntime.cpp:303)
(`ResolveHideHelmetActorValue`: editor ID, `_AV` retry, then form `B120B`),
[:336](../../src/Integration/StarfieldRuntime.cpp:336). `Initialize` verifies the
vanilla condition against the hard-coded form ID, not the configured AV, so a
non-default value passes verification while reads and writes go to a different
actor value. Shipped in `settings.json` and pinned by
[ProtocolTests.cpp:3256-3304](../../test/ProtocolTests.cpp:3256).

Change: resolve `m_hideHelmetAV` from the form ID directly (as
`m_forceHideHelmetAV` already is), drop the field, the `ReadValue`, the shipped
key and the test pin; the retired-key reporting in `SettingsBridge` already
handles old files. Impact: ~25 lines and one fewer user-facing trap.
Confidence: medium-high (confirm no released profile relies on it).

### B6. `Protocol` repeats its "abandon everything" prefix

[Protocol.cpp:143-152](../../src/Core/Protocol.cpp:143) (`SealForCockpitDeparture`)
and [:570-578](../../src/Core/Protocol.cpp:570) (`Reconcile`) share an identical
six-line prefix (`SetHairFade`, `EndHelmetHold(false)`, `Abort(false)`,
`m_manualOverride.reset()`, `m_pending.reset()`, `ClearCommitment()`);
[`Tick` loading :246-255](../../src/Core/Protocol.cpp:246) and
[`Interrupt` :517-518](../../src/Core/Protocol.cpp:517) are close variants.

Change: one private `AbandonAll(bool restoreStow)` helper. Impact: ~10 lines;
the state machine itself (`Submit`, `Tick`, `OnSceneEnd`) is dense but
tested and should not be restructured for its own sake. Confidence: high.

### B7. Small duplicates worth folding when touching the file

- `HairVisibility`: the clear-targets/objects/root block appears in `Restore`
  ([:77](../../src/Integration/HairVisibility.cpp:77)), `Release`
  ([:85](../../src/Integration/HairVisibility.cpp:85)) and the reset branch of
  `Tick` ([:157](../../src/Integration/HairVisibility.cpp:157)). One `Forget()`.
- `StarfieldRuntime`: `m_stowedRetryHelmetForm = ...; m_stowedRetryFrames = 0;`
  at :1297, :1312, :1366, :1386, :1395 (plus :419 and :1030 variants). One
  `ResetStowRetry(form)`.
- `m_observedVisualSealed` is derived by the same expression at
  [:859](../../src/Integration/StarfieldRuntime.cpp:859) and
  [:900](../../src/Integration/StarfieldRuntime.cpp:900). One `ObservedSealed()`.
- `ProbeAirlockExterior` ([:648](../../src/Integration/StarfieldRuntime.cpp:648))
  and the tail of `ClassifyDepartureReference`
  ([:684](../../src/Integration/StarfieldRuntime.cpp:684)) both classify an
  exterior reference the same way. One `ClassifyExteriorReference`.
- `EnsureProxy` ([:1087](../../src/Integration/StarfieldRuntime.cpp:1087)) and
  `AttachProxy` ([:1196](../../src/Integration/StarfieldRuntime.cpp:1196)) each
  snapshot profiler zone totals before/after and format "total/native ms".
  One `ZoneDelta` helper.
- `SceneGraph.cpp`: `ReadChildren` ([:185](../../src/Util/SceneGraph.cpp:185))
  and `ReadChildArray` ([:217](../../src/Util/SceneGraph.cpp:217)) read the same
  header with the same validity rule; `ValidateNodePair` (:286) reads the
  array only to discard it, then `AttachChild` re-reads it twice via
  `CountEntries` (:373, :383). Let `ReadChildren` reuse `ReadChildArray`;
  return the array from validation.
- `Notify` ([:1500](../../src/Integration/StarfieldRuntime.cpp:1500)) copies the
  message into a `std::string` to null-terminate; `BSFixedString` has a
  `string_view` constructor.
- [pch.h](../../src/pch.h): `<functional>` has no user.
- `IsScalpHairGeometry` ([HairGeometryNames.h:27](../../src/Core/HairGeometryNames.h:27))
  lowercases the name once per model stem; rematch-only, low impact.

### B8. `xmake.lua` test target lists all eight `src/Core/*.cpp` files by name

[xmake.lua:140-150](../../xmake.lua:140). `add_files("src/Core/*.cpp", ...)` is
equivalent today and stops the list drifting when a Core file is added.
Confidence: high.

### B9. Five Papyrus natives have no caller in the repo

[SuitProtocolNative.psc](../../dist/Scripts/Source/SuitProtocolNative.psc) and
[Papyrus.cpp](../../src/Papyrus.cpp): `SetEnvironmentUnsafe` (a strict subset of
`SetEnvironmentState`), `Interrupt`, `DebugStowProxy`, `DebugClearProxies`,
`GetPhase` are bound and implemented but no runner, fixture, doc, README console
list or packaging check references them. They are shipped public API, so this
is an API decision; `SetEnvironmentUnsafe` at least is pure redundancy.
Confidence: high on "unused in repo", low on "safe to remove".

## C. In-game test harness (PowerShell)

`Harness.ps1` (94 lines) is the right seam but only holds lease, command
dispatch, log slicing and reporting. The 20 `Run-*.ps1` scripts (2,417 lines)
each rebuild the same observation vocabulary on top of it; roughly 450-500 lines
are six helpers under different names, with regexes and timeouts drifting
between copies.

### C1. Every runner redefines the "fresh dump" helper, and 11 of them wait on the wrong end marker

19 of 20 runners contain "count log lines, `cgf DebugDumpX`, `Wait-Observed`
until an end regex" (for example
[Run-Departure.ps1:6-11](../../test/game/Run-Departure.ps1:6),
[Run-Companion.ps1:8-13](../../test/game/Run-Companion.ps1:8)). Four different
end regexes are used for the same protocol dump. The real last line is
`[EnvironmentProbe] safeAirlockInterior=`
([StarfieldRuntime.cpp:731 region](../../src/Integration/StarfieldRuntime.cpp:720)),
but nine scripts key on `ship inSpace=` (the line before it) and two on
`[ProtocolDump] automatic`, so those dumps can be captured one line short.
Timeouts vary 3/4/5/8 s with no stated reason.

Change: `Get-Dump -Kind Protocol|Companion|Both` in `Harness.ps1` holding one
end-marker table, and `Wait-Dump -Pattern -Timeout`. Impact: ~100 lines; one
correct end marker. Confidence: high (verified).

### C2. `Since` and every line-count baseline re-read the whole log through the object pipeline on each poll tick

[Harness.ps1:31,56](../../test/game/Harness.ps1:55) uses
`Get-Content | Select-Object -Skip`, the slowest way to tail a file in
PowerShell; ~70 `@(Get-Content ...).Count` one-liners across runners take a
baseline the same way. Each dump costs a full read for the baseline plus a
full read every 150 ms inside `Wait-Observed`; `Stable`/`State` nest that in
another loop. On a multi-MB log late in a run this can dominate the 4-8 s
dump windows.

Change: implement `Since` with `[IO.File]::ReadAllLines` and array slicing
(or a byte offset tail), and add `Get-LogMark`. Impact: large per-poll CPU/IO
cut, ~70 one-liners removed. Confidence: high on direction, magnitude
unmeasured.

### C3. Phase-settle, loaded-cell and automatic-preamble waiters are rewritten in 14, 17 and 6 runners

- Settle: `phase=X stable=X desired=X` waiter in 14 runners, differing on
  whether `visual=`, `active=false`, `helmetHold=false`, `pending=NONE` are
  required and on timeouts 10-45 s. `Run-Deferrals.ps1:31-46` evaluates the
  same predicate twice.
- Cell: a loaded-cell waiter as a function in 5 runners and inline in ~12
  (`Run-DoorReversal.ps1:36-44` hand-rolls a stopwatch loop instead of
  `Wait-Observed`).
- Preamble: the automatic-companion guard, settings-log isolation regex,
  `Copy-Item $PSCommandPath` self-copy and `Get-GameState` capture repeat in
  6-19 runners.

Change: `Wait-PlayerSettled`, `Wait-CompanionSettled`, `Wait-Cell`, and a
`Start-SuitCheck -RequireAutomatic -RequireCell` that performs the preamble.
Impact: ~185 lines, one definition of "settled". Confidence: high.

### C4. Further harness duplication

- Fixture-integrity hash loop and private save-and-wait block copied in
  4-5 runners each; two of four require `Length -gt 0`, two do not.
- `Run-Deferrals.ps1` and `Run-DoorReversal.ps1` keep a pre-harness `Probe` /
  `Check` / `Endpoint` idiom with their own `.jsonl` evidence files.
- Ship-sample, the 150-char home-ship regex and `Clearance` helpers appear in
  3-4 runners each; the trajectory poll loop in 3 (`Run-DepartureApproach`
  also issues `DebugDumpProtocol` every 150 ms during the path, compounding
  C2); the scene start-gap computation in 3 with 1.95 vs 1.99 lower bounds.
- `Run-HelmetVariants` and `Run-HelmetVisibility` share ~60 lines of per-case
  scaffolding.
- `tools/Test-Companion.ps1:92-142` compiles eleven Papyrus scripts with
  eleven copy-pasted blocks; a fixture table and one loop would do.
- `tools/Test-Arrival.ps1:77-78` vs `:119-120` duplicate the payload list;
  both tools hard-code the harness path and `Test-Companion.ps1:101` a
  date-stamped candidate build directory.
- `packaging/build-archive.ps1:162-171` re-verifies files that `Copy-Required`
  just produced; the check cannot fail. Stage-path safety is checked twice.
- Form IDs are passed to `cgf` as int32 in three runners and raw uint32 in
  two; one `ConvertTo-PapyrusInt`.

Impact across C4: ~250 lines. Confidence: high.

## D. Authoring tools (Python)

The fit-survey family (`survey_helmet_fits` as library; `inspect`, `prepare_assets`,
`verify`, `build` as thin CLIs; offline test) is well factored. The AF-motion
family (`align_helmet_contact`, `clip_native_animation`, `prepare_mq101_preview`,
`integrate_lin_equip`, `prepare_lin_removal_preview`, `refine_helmet_clearance`)
has no shared module: its helpers live inside two historical CLIs and are
copy-pasted. No unused imports or unreferenced functions were found.

### D1. Forward-kinematics pose walk and bind decode copied five times

[refine_helmet_clearance.py:75-100](../../authoring/refine_helmet_clearance.py:75)
(`Skeleton`) is the clean version; near-identical inline copies in
`clip_native_animation.py:140-154`, `prepare_mq101_preview.py:40-63`,
`integrate_lin_equip.py:57-74`, `prepare_lin_removal_preview.py:106-122`, with
a dense-track variant in `align_helmet_contact.py:186-215`. The bind decode
`struct.unpack_from("<4f", data, 80 + i * 96)` appears verbatim in three files.

Change: promote `Skeleton` into a shared `authoring/af_motion.py`; have the
others import it. Impact: ~60 lines. Confidence: high (verified).

### D2. Per-user hard-coded converter path breaks the documented `--preview` regeneration

[refine_helmet_clearance.py:241](../../authoring/refine_helmet_clearance.py:241)
hard-codes `C:\Users\skunko\...\MeshConverter.py`, which does not exist on this
machine; every other script takes `--mesh-converter`. The rig path,
`alignment-report.json`, CALUMI DLL and native importer paths are each
duplicated as constants across four scripts.

Change: one `paths` block in the shared module with argparse/env override; add
`--mesh-converter` to `refine`. Confidence: high (verified).

### D3. Import-order side effect

[prepare_mq101_preview.py:20-23](../../authoring/prepare_mq101_preview.py:20)
inserts a hard-coded `glb2af/tools` path into `sys.path` at import;
[refine_helmet_clearance.py:22-25](../../authoring/refine_helmet_clearance.py:22)
(`from af_blocks import Clip`) only works because the line above imports
`prepare_mq101_preview` first, and two more scripts import `ROOT, TOOLS,
decode_rig, transform` from that CLI as if it were a library.

Change: the shared module owns the tools path explicitly. Confidence: high.

### D4. Math helpers duplicated between the two families

- `quaternion()` is byte-identical in
  [align_helmet_contact.py:144-155](../../authoring/align_helmet_contact.py:144)
  and [survey_helmet_fits.py:63-74](../../authoring/survey_helmet_fits.py:63)
  (verified by diff).
- `transform(q, t)` is defined three times and builds the 3x3 via three
  `af_retarget.qrot` calls per bone per frame; `rigid(rotation_from_quaternion)`
  from `survey` is the closed form (check `qrot`'s WXYZ convention first).
- The quaternion-angle "rotation error" expression appears six times, once
  without `abs` (can report up to 360 degrees); `smoothstep` three ways.
- The seated-contact tolerance loop is copied three times plus a variant.

Change: a small `rigid_math.py` both families import, plus `rotation_error`
and `contact_errors` in `af_motion.py`. Impact: ~70 lines. Confidence: high.

### D5. Offline performance

[clip_native_animation.py:32](../../authoring/clip_native_animation.py:28):
`sample()` rebuilds `[e["frame"] for e in entries]` for `bisect_right` on every
call; `compare()` calls it ~200k times for a 165-frame clip, and
`refine_helmet_clearance.py:200-201` runs full-skeleton FK twice per half-frame
when only a few bones are inspected. Convert tracks once to numpy arrays and
`np.searchsorted`; restrict FK to the needed subtrees. Seconds to sub-second;
offline, low urgency. Confidence: high.

### D6. Smaller items

- `integrate_lin_equip.py:49` and `:57` decode the rig twice.
- `prepare_mq101_preview.py:66,79,82` use magic bone indices (`binds[6]`,
  `binds[0]`, `binds[27]`) where `Skeleton.index` resolves by name.
- `survey_helmet_fits.py:229-231` `normalize` and
  `build_helmet_model_fits.py:23-28` `model_path` differ only by `meshes/`.
- `export_suit_preview_glb.py:42-55` duplicates `hierarchy` and worn-helmet
  selection from `build_blender_scene.py` (Blender scripts are documented as
  retained historical tools; low priority).
- `align_helmet_contact.py:80-106` `encode_carrier` is the single-track form
  of `clip_native_animation.encode`.
- AF frame-count header read, sha256-of-file and `load_converter` are each
  inlined 3-10 times.
- Two different `unit()` contracts share a name (`survey` row-wise zero-fill
  vs `refine` single-vector raise); rename before any merge.
- `refine_helmet_clearance.py:300-324` and `prepare_lin_removal_preview.py:130-144`
  still patch the retired `suitprotocol.hair.hide` / `hair.release` cue IDs
  into scene JSON (current cues are `hair.fade_out/fade_hidden/fade_in`).
  SCENE-CONTRACT.md says to use only the pinned generator's AF output, so this
  output is unconsumed. Flag only; the owner decides.

## E. C++ unit tests

[test/ProtocolTests.cpp](../../test/ProtocolTests.cpp): 5,632 lines, 162 tests,
1,452 `CHECK`s, one translation unit. The suite was rebuilt and run during
this review and passes (build 6.6 s, run 0.16 s). Every test is registered;
no test asserts retired behaviour as live. The 30-line non-fatal harness
(141-172) is deliberate per its comment and should stay. These findings keep
every assertion; they only consolidate.

### E1. Fixture prologue repeated 99 times; helpers defined mid-file

`FakeRuntime runtime; Protocol protocol{ runtime[, cfg] }; protocol.Reconcile(state);`
appears 99 times (102 `Reconcile` calls). Where a prologue also sets
`runtime.visualSealed = true` before `Reconcile(Sealed)`, that line is a no-op:
`Reconcile` already writes `SetVisualSealed(IsSealed(resolved))`
([Protocol.cpp:581](../../src/Core/Protocol.cpp:581)). The mid-test assignments
that feed the vanilla observer are real inputs and stay.

`StartHeldRemoval` (:1840), `Contains` (:3217), `WithDeferral` (:4585) and
`FinishActiveScene` (:4609) are defined mid-file, so earlier tests hand-roll
them: the commit-cue + `OnSceneEnd(true)` pair is written out ~12 times above
its helper; `.deferral`, `.loading`, `.inCombat`, `.dialogue` are hand-edited
on a `Context` at ~12 sites; `StartHeldRemoval` is reproduced manually three
times; `std::find(runtime.events...)` appears four times.

Change: a `Rig { FakeRuntime runtime; Protocol protocol; Rig(TargetState,
ProtocolConfig = {}) }` fixture, a `SettleAnimated(protocol, target)` helper
(Submit + Tick + FinishActiveScene) for the six commitment tests that share
that seven-line prologue, a `constexpr ProtocolConfig kNoDwell`, and all
helpers hoisted into one block after `FakeRuntime`. Impact: ~250 lines.
Confidence: high (counts verified).

### E2. 47 five-line `Request{...}` literals spell out the default priority

In 46 of 47, the explicit `.priority` equals `DefaultPriority(reason)`
([Types.h:177](../../src/Core/Types.h:177)); in 24 the style is `Full`, also the
default. The one deliberate exception (:616-626, `AnticipatedExposure` with
`VeryLow`, asserting promotion) must stay. The file already uses the one-line
`{ .target = X, .reason = Y }` form 60+ times.

Change: collapse to one-line initialisers. Impact: ~180 lines. Confidence:
high.

### E3. Five near-duplicate test pairs

`TestAutomaticUnsealWaitsForDwell` (:409) vs `TestExternalPolicyUnsealWaitsForDwell`
(:1620); `TestUnknownManualUnsealIsAllowed` (:1575) vs `...WhenGuardDisabled`
(:1598); `TestUnsafeManualUnsealIsRejected` (:1514) vs
`...BeforeInstallingOverrideWhenAlreadyExposed` (:1533);
`TestCriticalSealPreemptsActiveUnseal` (:353) vs `...AcceleratesActiveSeal`
(:382); `TestAdaptiveStyleUsesNormalPlayback` (:1312) +
`TestLegacyQuickStyleUsesNormalPlayback` (:1345). Each pair differs by one
input.

Change: one test per pair with a `for (auto x : {...})` loop, the idiom the
file already uses 48 times. Impact: ~100 lines. Confidence: high.

### E4. Hand-maintained `main()` registers 162 `RUN(...)` lines

[:5459-5625](../../test/ProtocolTests.cpp:5459), in an order unrelated to
definition order; every test name is written twice. Tests share no state
except the failure counter.

Change: a `TEST(name)` macro that self-registers into a static vector; `main`
iterates it. Impact: ~160 lines. Confidence: high.

### E5. Scene-document and schema tests re-read and re-parse the same files

`suitprotocol.osf.json` is read and parsed five times (:2317, :2483, :2569,
:2953, :5150), `FindProjectRoot()` walks the tree 14 times, the settings
schema is parsed three times. `findScene`/`countAction`/`hasCue` are local
lambdas (:2366-2390) re-implemented inline at :2491 and :3029-3061. Lines
:2404-2471 are 11 blocks of the same scene-id, stage-count, clip-file,
cue-frame shape. The schema group walk appears three times (:3343, :3417,
:3456); the comment at :3409 says defaults are pinned independently of the
parity test, so keep both tests and share only the walk.

Change: static-local cached `ProjectRoot()`, `SceneDocument()`,
`SettingsSchema()`; file-scope `FindScene`, `CueFrame`, `CountActions`,
`SchemaControls`; the 11 blocks as a data table. Impact: ~100 lines.
Confidence: high for caching and hoisting, medium for the table.

### E6. Source-text regression guards are brittle

Five tests grep `StarfieldRuntime.cpp`, `RuntimeService.cpp` and
`SceneGraph.cpp` as text (:4069-4132, :4157-4198, :4570-4583). `FunctionBody`
([:4077](../../test/ProtocolTests.cpp:4077)) ends a function at the first
`\n    }\n`, which breaks on any 4-space-indented closing brace inside it; a
stale test binary showed six of eight failures were these tests tripping on
identifier renames. They guard real 1.16.244 crashes per their comments, so
they are not dead.

Change: brace-count from the signature, and fold the five into one
table-driven `{file, function, mustContain[], mustNotContain[]}` test. Impact:
~30 lines; the gain is fewer false failures. Confidence: medium.

### E7. Smaller items

- The 65-line Python-constant tokenizer (:218-282) exists for one test
  (:2918). If `build_blender_scene.py` / `retime_helmet_handoff.py` read their
  stow values from `profiles.example.json`, the pin becomes JSON vs C++ and
  the parser goes away. Cross-cutting with `authoring/`; flag only.
- `TestCompanionSaveBetweenShipExitAndCleanupWrites` (:4750-4807) is nine
  loops deep (1,024 cases, 11 indentation levels); a flat case vector and
  `CheckCase` keeps the coverage and the readability.
- `TestHairCleanupPaths` (:2657-2727) indexes exits by `exit - interruptCount`
  with a seven-case switch; a named `enum class Exit` would name each path in
  failure output.
- `TestDoorTransitCannotExpirePendingRemoval` (:4906) asserts `DoorTransit`
  and `Protocol` without connecting them; the halves belong with :4938 and
  :4956. The tail of `TestCompanionCockpitArrivalWaitsForFreshRoster`
  (:507-517) re-tests what :577-598 covers.
- 14 positional `Ctx(t, unsafe, stable, animation)` calls with three or more
  bools; the file already uses designated `Context{...}` 16 times.
- `<cstdio>` is unused; `Run` is a template over a plain `void()`; `Contains`
  and the `std::find` sites could be `std::ranges::contains`.
- The test target has no PCH while the plugin target does
  ([xmake.lua:140](../../xmake.lua:140)); at 6.6 s the full build is already
  small, so splitting into per-area TUs is ergonomics only.
- Test names `TestTacticalHoldDelaysOnlyAutomaticUnseal` (:1384) and
  `TestTacticalCombatReplacesHold...` (:2164) use the retired "tactical"
  vocabulary while testing live post-combat-calm behaviour.

With E1-E5 applied and no assertion removed, the file lands around 4,700-4,900
lines; E4 and the authoring-JSON change take it to roughly 4,500.

## F. Housekeeping

- A stale git worktree sits at `.claude/worktrees/vigilant-bouman-aa42a4`
  (branch `jel/vigilant-bouman-aa42a4`, "Add offline helmet ground-to-worn fit
  survey"), excluded via `.git/info/exclude`. It is a full second checkout and
  shows up in repo-wide greps. Remove it if its branch is merged.

## Deliberately kept (checked, not findings)

Per DEVELOPMENT.md and in-code comments: the one-time vtable/RTTI contracts in
`SceneGraph.cpp` and `HairModelFade::Resolve`; the per-call NiRTTI, cycle,
duplicate, child-index, ownership and postcondition checks in attach/detach;
the guarded hide-value cache read and 1.16.244 gate; SEH `GraphRead` instead
of `VirtualQuery`; the per-tick re-key check in `HairModelFade::Apply`; the
stashed-scale hide instead of detach; the content-hash profile poll; the
`IRuntime` interface (one production implementation, but required by the test
fake); the `Quick` style alias; the retired-key lists in `SettingsBridge`.
Logging on hot paths is clean: every `REX::INFO/WARN/DEBUG` in the runtime is
behind an edge or event condition. No dead functions were found in `src/`.
