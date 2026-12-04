# Release packaging

Run `packaging/build-archive.ps1` from the repository root. It configures
`build/revival`, builds the DLL, runs core tests, compiles Papyrus into a clean
stage, and verifies an explicit ZIP allowlist and SHA-256. It does not deploy,
tag, or publish.

The payload includes the native Settings schema, `suitprotocol.osf.json`, six
third-person animations, three foley WAVs, profiles, the native plugin and its Papyrus scripts.
First-person playback adds `SuitProtocolFirstPerson.esm` and three AF/AFX pairs for equipping, removing and interrupting the Constellation helmet.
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
