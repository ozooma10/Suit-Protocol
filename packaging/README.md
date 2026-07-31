# Release packaging

Run from the repository root:

```powershell
packaging\build-archive.ps1
```

The script performs a pinned ReleaseDebug build, runs the core tests, compiles
`SuitProtocolNative.pex` with the Creation Kit Papyrus compiler, stages only the
public release allowlist, verifies the final ZIP entry-for-entry, and writes the
archive plus SHA-256 under `packaging/out/`.

Useful options:

```powershell
packaging\build-archive.ps1 -IncludePdb
packaging\build-archive.ps1 -SkipBuild -Tag rc1
```

`-SkipBuild` is intended only for a DLL already built and verified from the
current commit. Backup and `old_` animation files under `dist/` are deliberately
excluded from every archive.