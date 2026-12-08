# Suit Protocol tests

For the full offline check, use PowerShell 7 from the repository root.

```powershell
xmake f -y -m releasedbg -o build/revival
pwsh -NoProfile -File tools/Test-SuitProtocol.ps1
```

The runner builds the production DLL, checks the protocol, grip and fit catalog, runs Python and harness tests, then runs the timing gates. It exits on failure and saves the exit codes, binary hashes, source revision, working-tree status, budgets and timing results under `build/verification`. Pass `-Python <path-to-python.exe>` to use an environment with `authoring/requirements.txt` installed. For an individual suite, run its command directly.

```powershell
xmake build -y suit-protocol-test
xmake run suit-protocol-test
python -m unittest discover -s test -p 'test_*.py'
pwsh -NoProfile -File test/HarnessTests.ps1
```

## Performance budgets

```powershell
xmake build -y suit-protocol-bench
xmake run suit-protocol-bench
```

The native benchmark uses shipped assets and the same synthetic skeleton and mesh fixtures as the correctness tests. Each workload warms up once, takes 21 samples and gates on the nearest-rank p95. Sub-microsecond operations are batched, so their p95 describes batch means. Cold CPU or file-cache state is machine dependent. The default output is `build/suit-protocol-bench.json`. Two optional arguments select the report and budget file.

| Measured offline | What the measurement includes |
| --- | --- |
| Policy, roster, airlock and persistence | Policy decisions, four-actor snapshot lookup, a chamber update and scalar save/load ownership |
| Fit catalog and grip setup | Reading the shipped fit catalog, pair lookup, parsing and compiling the grip library, preparing a preset |
| First- and third-person playback | Equip and removal with a reachable arm skeleton, including first-person IK, bones and carried shell |
| Uncataloged mesh fitting | Exact decode and solve, submitting a cold request, the slowest frame-side resource delivery or polling step for each fit, and worker computation excluding waits for resource bytes |

The default limits are engineering targets in [performance-budgets.json](performance-budgets.json). The geometric worker has its own 40 ms target on the reference fixture. The frame side has a 4 ms submission budget and a 1 ms p95 budget for the slowest pump step per fit using memory-backed fixture bytes. The separate live first-equip gate requires every plugin tick and scene callback in the cold window to stay below 4 ms. Engine file reads, actor equipment, materials, proxies and renderer fades are included in [live profiling](game/README.md#performance). GPU time, whole-game FPS and latency inside other mods require separate capture.

### Profile an extracted helmet

Pass a Data directory containing the extracted `meshes` and `geometries` trees, the report path, the ground NIF, and the worn NIF for each applicable armor addon. Supply the worn models for one actor sex per run. This example uses the Ground Crew helmet.

```powershell
xmake run suit-protocol-bench --helmet-asset C:/Temp/HelmetData build/groundcrew.json clothes/spacesuit_groundcrew/spacesuit_groundcrew_01_helmet_go.nif clothes/spacesuit_groundcrew/spacesuit_groundcrew_helmet_m.nif
```

The first pass times loose-file reads with the OS cache in its current state. The next 21 passes start each fit from the same in-memory resource bytes and report median, p95 and maximum milliseconds. Indexed preparation and geometric computation have separate timings. The geometric step runs on the benchmark thread to isolate its cost. The report includes vertex counts, asset sizes and the selected fit. Valid inputs yield `exact`, `geometric` or `no-match` and exit zero. Missing or unreadable resources, inconsistent repeat results and output errors exit nonzero. This mode reports measurements for the supplied asset without applying the synthetic fixture's timing limits.

## Coverage boundaries

- `ProtocolTests.cpp` exercises protocol transitions, interruptions, delayed
  evidence, actor ownership, persistence, settings parsing, profile loading,
  memory-read rejection, and profiler accounting. It also checks the shipped
  scene graph, attachment cues, lane ordering, and presentation continuity.
- The Python suites exercise motion math, generated fit freshness, geometric
  rejection, plugin/archive precedence, cache invalidation, and publication.
  CLI help checks preserve use without private native authoring dependencies.
- `HarnessTests.ps1` checks runner leases, failure reporting, cleanup, fresh log
  observation, save completion, and PowerShell syntax without a game session.
- `HelmetFitCatalogCheck.cpp` loads generated correction files through the real
  native catalog. It remains useful at the Python/native format boundary.
- [Game scenarios](game/README.md) check engine integration and collect visual
  evidence. Their overlap with core tests covers different execution paths.

## Audit decisions — 2026-10-23

- Removed native source-string checks for call names, statement order, fixed
  addresses, and hot-path implementation details, along with their C++ function
  parser and its test. They could pass for dead code and fail on harmless edits.
  Preserved actual memory-read rejection and nested profiler accounting tests.
- Removed Python-constant scraping from the profile tests and assertions that
  copied the built-in stow coordinates. Retained shipped example loading and
  folded partial-field inheritance into the profile parser test.
- Removed the narrow hair interruption/load test, covered by `TestHairCueBinding`
  and `TestHairCleanupPaths`. Moved its immediate-load-restoration assertion into
  the cleanup matrix. Removed the committed-unseal stow test, covered by
  synchronous callback replay and shipped-scene playback tests.
- Removed Python's stale attachment-cue test, which assumed schema-1 scenes and
  the old `node` field. `TestHelmetSceneAttachmentsUseIdentityAndFitCues` owns
  that contract against the current schema-2 payload.
- Removed duplicate in-process imports before CLI subprocess checks and a JSON
  formatting-dependent option-order assertion. Kept settings defaults and
  value-parsing contracts.

Engine shutdown, native ABI, proxy rebinding and rendered appearance require
the relevant live acceptance checks.
