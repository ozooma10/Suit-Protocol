# Suit Protocol tests

Run the offline suites from the repository root:

```powershell
xmake build -y suit-protocol-test
xmake run suit-protocol-test
python -m unittest discover -s test -p 'test_*.py'
pwsh -NoProfile -File test/HarnessTests.ps1
```

Python needs the packages in `authoring/requirements.txt`. The native target uses
the project's configured XMake dependencies. These commands do not launch or
deploy to the game.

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

Engine shutdown timing, native ABI correctness, proxy rebinding, and hot-path
cost still require code review and the relevant live acceptance checks. Passing
offline tests does not qualify those behaviors. No runtime code or game
scenarios were changed by this audit.
