# Release packaging

Run from the repository root:

```powershell
packaging\build-archive.ps1
```

The script performs a pinned ReleaseDebug build, runs the core tests, compiles
`SuitProtocolNative.pex` with the Creation Kit Papyrus compiler, stages only the
public release allowlist, verifies the final ZIP entry-for-entry, and writes the
archive plus SHA-256 under `packaging/out/`.

Packaging first runs `authoring\regenerate.ps1 -Check` and rejects stale direct-route
outputs. The check is local and does not depend on a sibling OSF Studio checkout.

Useful options:

```powershell
packaging\build-archive.ps1 -IncludePdb
packaging\build-archive.ps1 -SkipBuild -Tag rc1
packaging\build-archive.ps1 -SkipRouteParity
```

`-SkipBuild` is intended only for a DLL already built and verified from the
current commit. `-SkipRouteParity` is an explicit emergency escape hatch and is
never implied by a missing external checkout. Override Papyrus discovery with
`-PapyrusCompiler`, `-PapyrusSourceDir`, or the corresponding
`STARFIELD_PAPYRUS_COMPILER` / `STARFIELD_PAPYRUS_SOURCE` environment variables.
