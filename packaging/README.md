# Release packaging

Run `packaging/build-archive.ps1` from the repository root. It configures
`build/revival`, builds the DLL, runs core tests, compiles Papyrus into a clean
stage, and verifies an explicit ZIP allowlist and SHA-256. It does not deploy,
tag, or publish.

The payload includes the native Settings schema, `suitprotocol.osf.json`,
the generated `helmet-model-fits.osf.json`, five
animations, sounds, profiles, plugin and Papyrus API. There is no Studio/overlay
regeneration step or route-parity bypass.

Options: `-IncludePdb`, `-Tag rc1`, `-SkipBuild`. Use SkipBuild only with output
verified from current source. Override Papyrus discovery via `-PapyrusCompiler`,
`-PapyrusSourceDir`, or `STARFIELD_PAPYRUS_COMPILER` / `STARFIELD_PAPYRUS_SOURCE`.
Package verification is separate from the live Constellation acceptance checks.

After editing scene cues or the checked-in fit table, run
`python authoring/build_helmet_model_fits.py`. Core tests reject fitted scene
variants that diverge from the base scene contract.
