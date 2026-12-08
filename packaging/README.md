# Release packaging

Run `packaging/build-archive.ps1` from the repository root. It configures
`build/revival`, builds the DLL, runs core tests, compiles Papyrus into a clean
stage, and verifies an explicit ZIP allowlist and SHA-256. It does not deploy,
tag, or publish.

The payload includes the native Settings schema, `suitprotocol.osf.json`, six
third-person animations, two first-person animations (`helmet_1p_equip.af` and
`helmet_1p_remove.af`), four foley WAVs, `grip-library.json`, the fit catalog,
profiles, the native plugin, and its Papyrus scripts. First-person playback runs
entirely in memory through OSF Animation's native first-person scene runtime and
`OSF_RegisterClipPoseV1`, shipping zero ESMs, zero placeholder slot files, and
performing zero runtime writes into `Data/meshes/`.
Lin and Heller equip sounds play from Starfield's sound bank.
The archive installs the [player guide](PLAYER_README.md) as
`SFSE/Plugins/SuitProtocol/README.md` alongside the license and asset notices.

Options: `-IncludePdb`, `-Tag rc1`, `-SkipBuild`. Use SkipBuild only with output
verified from current source. Override Papyrus discovery via `-PapyrusCompiler`,
`-PapyrusSourceDir`, or `STARFIELD_PAPYRUS_COMPILER` / `STARFIELD_PAPYRUS_SOURCE`.
Package verification is separate from the live Constellation acceptance checks.

After editing the checked-in fit table, run
`python authoring/build_helmet_model_fits.py`. Core tests require identity prop
attachments and a same-frame fit/appearance cue for every attach in the base scenes.
