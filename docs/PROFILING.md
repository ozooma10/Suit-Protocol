# Profiling Suit Protocol

Suit Protocol ships with a three-layer performance profiling bench so you can audit every subsystem offline, capture multi-threaded live gameplay timelines, compare before/after optimizations, and keep the shipping DLL completely uninstrumented.

| Layer | What it measures | Binary |
| --- | --- | --- |
| **Offline Audit Bench** (`suit-protocol-bench` + `Run-AuditBench.ps1`) | 87 deterministic Core & Util workloads across 7 categories: p50/p95/p99/max/stddev latency, 60 Hz frame share, and exact per-operation heap allocations & bytes | Standalone native benchmark (`suit-protocol-bench.exe`) |
| **Live Profiling Override** (`--profiling=y` + `Invoke-Profiler.ps1`) | Multi-threaded live gameplay profiling across Game Main, all 14 OSF animation worker callbacks, `FirstPersonState::GetRotation` camera hook, `DeferredHelmetFit` worker, event sinks, lock waits, inclusive + exclusive (self) time, per-scope p50/p95/p99 histograms, heap allocations, and Chrome/Perfetto `.trace.json` timelines | Separate dev-only MO2 override (`Suit Protocol Profiling`) |
| **WPR / WPA CPU Sampling** (`Capture-Cpu.ps1`) | Function-level CPU sampling including engine, CommonLibSF, and third-party code | Unmodified shipping DLL |

## Production Safety (Zero Shipping Overhead)

All live deep-profiler instrumentation uses `SP_PROFILE_*` macros (`src/Profiling/Profile.h`). Unless configured with `--profiling=y`:

- Every macro compiles to nothing (or the plain C++ expression/lock it wraps).
- `src/Profiling/*.cpp` (`Profiler.cpp`, `AllocationHooks.cpp`, `ProfilerHost.cpp`) are excluded from the build.
- Every `--profiling=y` DLL embeds the `SuitProtocolProfilingBuild` safety marker. Both `xmake build suit-protocol-deploy` and `packaging/build-archive.ps1` refuse to deploy or package any DLL containing it.
- `suit-protocol-profiler-test` compiles `test/ProfilerNoopTest.cpp` with `SUIT_PROTOCOL_PROFILING=0` to verify zero side effects and normal RAII locking in production builds.

## 1. Offline Audit Bench (Microbenchmarks + Allocations + Baseline Diffs)

Run the full 87-workload audit, save a named baseline, and generate an interactive HTML dashboard:

```powershell
pwsh -NoProfile -File tools/profiling/Run-AuditBench.ps1 -SaveBaseline initial -OpenHtml
```

After making an optimization, re-run and compare side-by-side against your baseline:

```powershell
pwsh -NoProfile -File tools/profiling/Run-AuditBench.ps1 -Compare initial -OpenHtml
```

Useful filters and options:

```powershell
# Audit only one subsystem category (policy, audio, tether, pose, first_person, assets, util)
pwsh -NoProfile -File tools/profiling/Run-AuditBench.ps1 -Category tether -Compare initial

# Audit only workloads performing heap allocations
pwsh -NoProfile -File tools/profiling/Run-AuditBench.ps1 -OnlyAllocating -SortBy allocs

# List all registered workloads, categories, and frequency tiers
xmake run suit-protocol-bench --list

# Profile a specific extracted helmet asset (loose read + 21 in-memory repeats)
xmake run suit-protocol-bench --helmet-asset C:/Temp/HelmetData build/groundcrew.json `
  clothes/spacesuit_groundcrew/spacesuit_groundcrew_01_helmet_go.nif `
  clothes/spacesuit_groundcrew/spacesuit_groundcrew_helmet_m.nif
```

Artifacts are written under `build/profiles/<timestamp>-<label>/`:
- `bench.json` / `bench.csv`: raw per-workload measurements (schema 2)
- `audit-summary.json`: normalized audit summary, category rollups, automated efficiency findings, and baseline diff
- `audit-dashboard.html`: standalone interactive dashboard (searchable, sortable, category/tier/alloc filters, 60 Hz frame-budget bars)
- `profiler-overhead.log`: `suit-protocol-profiler-test --overhead-bench` measurements

## 2. Live In-Game Multi-Threaded Profiling Override

### Build and Enable

With Starfield closed:

```powershell
pwsh -NoProfile -File tools/profiling/Build-ProfilingOverride.ps1
```

This configures `--profiling=y` into isolated `build/profile`, deploys only `meta.ini`, `Suit Protocol.dll`, and `Suit Protocol.pdb` to `<XSE_SF_MODS_PATH>\Suit Protocol Profiling`, verifies the normal `Suit Protocol` mod's DLL is untouched, and restores normal `--profiling=n` xmake config.

In MO2, enable **Suit Protocol Profiling** at a higher priority (lower in the left pane) than **Suit Protocol**, then launch Starfield. Disable it when done profiling.

### Capture Modes and Commands

The profiling DLL begins in `stats` mode on plugin load so boot, `Grip::Install()`, and first-frame runtime initialization are captured automatically. Commands are sent atomically via `<Documents>\My Games\Starfield\SFSE\SuitProtocol\profiles\command.json`:

```powershell
# Start a Perfetto timeline trace while testing a scenario (focuses Starfield automatically)
pwsh -NoProfile -File tools/profiling/Invoke-Profiler.ps1 -Command start -Mode trace -Label cydonia-stowed -Focus

# Optional instant marker on the timeline
pwsh -NoProfile -File tools/profiling/Invoke-Profiler.ps1 -Command mark -Label airlock-cycle -Focus

# Dump stats + Perfetto trace and display the ranked console audit immediately
pwsh -NoProfile -File tools/profiling/Invoke-Profiler.ps1 -Command dump -Label cydonia-stowed -Show -Focus
```

| Command | Effect |
| --- | --- |
| `start [-Mode stats\|trace]` | Reset window and start recording (`stats` ~40 ns/scope, `trace` ~44 ns/scope, `off` ~0.7 ns/scope) |
| `stop` | Stop recording (frames still timed); retains data until `start`/`reset` |
| `dump [-Reset] [-Show]` | Snapshot and write `<stamp>-<label>.stats.json` (and `.trace.json` in trace mode) on a background writer thread |
| `mark -Label <name>` | Emit a global timeline marker |
| `reset` | Start a clean window in the current mode |
| `status` | Report current mode, label, ring size, and last dump paths |

Pass `-AutoDump on` to automatically dump and reset on player scene end and world reset.

### Inspecting Live Results & Perfetto Timelines

```powershell
# Analyze newest live dump in console + generate interactive HTML dashboard
pwsh -NoProfile -File tools/profiling/Show-ProfileStats.ps1 -Html build/profiles/live.html -OpenHtml

# Compare two live captures (before vs after optimization)
pwsh -NoProfile -File tools/profiling/Show-ProfileStats.ps1 -Path after.stats.json -Compare before.stats.json -SortBy self

# Find hot-path heap allocations in live gameplay
pwsh -NoProfile -File tools/profiling/Show-ProfileStats.ps1 -OnlyAllocating -SortBy allocs
```

Open any `.trace.json` file in `https://ui.perfetto.dev` (or `chrome://tracing`) to inspect exact cross-thread timelines across **Game Main**, OSF animation worker threads, the camera hook, and **SuitProtocol FitWorker**, complete with `Frames` track (`modUs`, `mainUs`, `workerUs`) and per-event allocation args.

### Instrumented Live Categories

| Category | Covers |
| --- | --- |
| `Boot` | Plugin load, `kPostDataLoad`, `Grip::Install` (library compile + 14 callback registrations), `Papyrus::Register`, first-frame `InitializeRuntime` |
| `Tick` | `Tick.Total` and every phase/subsystem independently: `FrameUI`, `Environment`, `CollectFit`, `PlaceObserve`, `HelmetPresentation`, `AirlockPoll`, `ExposureAudio`, `DrainCommands`, `ProxyMaintenance`, `ProceduralKinematics`, `ActivityObserve`, `Availability`, `PerspectiveHandoff`, `CollarVaporEnv`, `PolicyObservation`, `MaintainPresentation`, `Protocol`, `HairVisibility`, `FirstPersonFade`, `Headlamp`, `CollarVapor`, `FirstPersonJuice`, `CompanionProximity`, `CompanionStagger`, `CompanionTick`, `DevTelemetry`, `Reconciliation`, `WorldReset` |
| `Anim` | All 14 OSF animation worker callbacks (`SampleGrip`, `SampleEquip.*`, `SampleStowedToHead.*`, `SampleWaistHold`, `SampleHeldToStow`, `SampleStowToHeld`, `SampleHeldToStowTucked`, `SampleStowToHeldTucked`, `SampleFirstPerson.*`) and sub-stages (`MotionApply`, `WaistHoldPose`, `HeadNeckJuice`, `MassBalance`, `HeadHandoff`, `FirstPersonMotion`, `FirstPersonLag`) |
| `Camera` | `FirstPersonState::GetRotation` hook (`Camera.FirstPersonGetRotation`, plus `FastPathSkip` / `ImpulseApplied` counters) |
| `Tether` | Belt carabiner tick, layout refresh, 10-bone live LBS anchor, environment sampling, 2-link pendulum step, scene-graph writes, helmet placement |
| `Proxy` | Proxy cloning/ensure, stow handoff lerp, pickup blend |
| `Fit` | Ground NIF/mesh load, helmet profile measurement, runtime fit solve, `DeferredHelmetFit` worker thread, spacesuit hip profile measure, grip prepare, actor binding publish |
| `Presentation` | Native condition evaluation, inventory scans, actor-value writes (`SetVisualSealed`) |
| `Companion` | Per-companion session tick, binding, follower roster reads, scene events, active count gauge |
| `Scene` | Mid-motion perspective handoff, NPC approach cone scans |
| `Vfx`, `Audio`, `Airlock`, `Event`, `Lock` | Collar vapor trigger/tick, 1P fade, hair fade, headlamp tick, Wwise acoustics state, controller haptics, airlock trigger reads, event sinks, `Lock.CommandQueue` / `Lock.Protocol` acquisition waits |

## 3. CPU Sampling with WPR / WPA

For sampling inside Starfield itself or CommonLibSF on the unmodified shipping DLL, run an elevated PowerShell while Starfield is open:

```powershell
pwsh -NoProfile -File tools/profiling/Capture-Cpu.ps1 -Label cydonia-stowed
```

Press Enter after reproducing the scenario to save the `.etl` under `build/profiles/etw/` and launch Windows Performance Analyzer with Suit Protocol's local PDB paths preconfigured.
