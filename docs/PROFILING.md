# Profiling

Profiling code is compiled out of normal builds, and a profiling build can't be deployed or packaged by
accident.

## Offline

Benchmarks the core code and opens an HTML report.

```powershell
pwsh tools/profiling/Run-AuditBench.ps1 -SaveBaseline before
```

After your change:

```powershell
pwsh tools/profiling/Run-AuditBench.ps1 -Compare before -OpenHtml
```

## In game

With Starfield closed, build the profiling DLL. It goes in its own MO2 mod, **Suit Protocol Profiling**.

```powershell
pwsh tools/profiling/Build-ProfilingOverride.ps1
```

Give that mod a higher priority than Suit Protocol and start the game. Record a scenario:

```powershell
pwsh tools/profiling/Invoke-Profiler.ps1 -Command start -Mode trace -Label airlock -Focus
```

Play it, then save and print the results:

```powershell
pwsh tools/profiling/Invoke-Profiler.ps1 -Command dump -Label airlock -Show -Focus
```

Open the `.trace.json` file at [ui.perfetto.dev](https://ui.perfetto.dev) for a timeline. Use
`Show-ProfileStats.ps1` to compare two dumps. `cgf "SuitProtocolNative.DebugDumpPerf"` also logs
per-zone `FrameProfiler` totals and resets its counters on profiling builds. Disable the mod when
you're done.

## Whole game

`tools/profiling/Capture-Cpu.ps1` samples the normal build and the game with Windows Performance Recorder. Run
it as administrator.
