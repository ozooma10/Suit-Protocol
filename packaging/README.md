# Packaging

```powershell
pwsh packaging/build-archive.ps1
```

This builds, tests and zips a release into `packaging/out`. It never deploys or publishes. Use `-Tag rc1` to
label the zip or `-IncludePdb` to add symbols.

New files under `dist/` ship only if you add them to `$distFiles` in the script.

`build-grip-overlays.ps1` zips the separate Helmet Studio mods.

`nexus/` has the mod page text (`description.bbcode.txt`), cover and clips. Select **AI Media** in the Nexus
disclosure for the page text and clips.
