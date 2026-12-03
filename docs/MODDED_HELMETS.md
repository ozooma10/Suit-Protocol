# Installed helmet corrections

Suit Protocol can load additional ground/worn model corrections without a DLL
rebuild. The offline fitter discovers standalone helmets in an installed load
order, resolves their winning meshes, and generates a separate Data-root mod.
It is a preparation command, not a background process or an in-game scan.
Run it again after changing helmet mods, loose mesh replacements or load order,
then restart Starfield to load the new corrections.

This milestone aligns the helmet prop and inherited hip/handoff placement. It
does not change finger grips, animation clearance, first-person presentation or
the rules for automatic helmet visibility. Equipped items must still be detected
as helmets by the existing runtime (normally their vanilla helmet keywords).

To fit a carried model visually and ship it with the hand grip in one JSON, follow the
[Helmet Studio author guide](HELMET_GRIPS.md).

## Generate corrections

Requires Python 3.10+, NumPy, SciPy, and a working `MeshConverter.py` with its matching
`MeshConverter.dll` beside it. Use the Starfield MeshConverter already used by the
authoring tools. The converter and extracted game assets are not distributed.

Install the Python dependencies with `python -m pip install -r authoring/requirements.txt`.
SciPy supplies the spatial search for geometric matching. Without it, exact
matches still work and geometric candidates are excluded with an install hint.

From the repository root, for an MO2 installation:

```powershell
python authoring/fit_installed_helmets.py `
  --data 'C:/Games/Starfield/Data' `
  --mo2-profile 'C:/Modding/MO2/profiles/My Profile' `
  --mesh-converter 'C:/Tools/MeshConverter/MeshConverter.py'
```

The tool reads the profile; it does not launch MO2 or modify its configuration.
It assumes the usual `profiles`, `mods`, and `overwrite` sibling directories.
Use `--mo2-mods` and `--mo2-overwrite` for custom locations. Enabled mods are
read in MO2 priority order; disabled mods are ignored, and overwrite wins.

For a normal installation or a process launched through MO2's virtual filesystem,
use `--plugins path/to/plugins.txt` instead. Only starred entries are enabled,
alongside installed official masters and required dependencies. An alternative
`--load-order path/to/enabled.txt` accepts an explicit enabled-only list in
increasing priority order; do not pass an unfiltered MO2 `loadorder.txt`, which
also contains disabled plugins.

The game-root `Starfield.ini` is read first. With `--mo2-profile`, profile
`Starfield.ini`, `StarfieldCustom.ini`, and `initweaks.ini` follow. Supply any
additional effective INIs with repeated `--ini` arguments, in override order.
Profiles using shared My Games settings need those paths supplied explicitly.
Use `--ccc` for the effective My Games `Starfield.ccc` override, if present;
otherwise the game-root file is used. Active `sTestFile` entries replace the
plugins.txt additions, as in Starfield.

Other options:

- `--asset-root DIR`: another Data root, increasing priority; useful for portable
  mod layouts. Loose files win over archived copies.
- `--archives FILE`: an explicit active BA2 list, increasing priority, replacing
  archive discovery. Use it for nonstandard archive loading/ordering. Normally
  INI archives are followed by active plugins' matching BA2 files.
  Conflicting copies within one plugin's automatically discovered archives are
  rejected until an explicit order is supplied; alphabetical names are not used
  to guess which geometry wins. A later plugin or loose override resolves this.
- `--output DIR`: generated Data-root mod folder.
- `--cache DIR` and `--report FILE`: override local diagnostic/cache locations.
- `--exact-only`: disable geometric matching and use the original exact-only
  acceptance policy. Its cache entries are separate from the broader policy.

Defaults produce:

```text
build/installed-helmet-fits/mod/
  SFSE/Plugins/SuitProtocol/HelmetFits/50-installed.json
build/installed-helmet-fits/report.json
build/installed-helmet-fits/cache/*.json
```

Install the contents of `mod/` as a separate enabled MO2 mod, or install that
Data-root payload in the game. Rebuild/install the updated Suit Protocol DLL
too. Keep the generated mod private to this load order. The report lists the
selected plugins, roots, archives, forms, geometry hashes and reasons for every
pair requiring review. MeshConverter builds can print extensive native debug
output; redirect the command's output to a log when desired.

No installed meshes, plugins, profiles, existing `profiles.json`, or built-in
fit measurements are edited. Extracted geometry is temporary and removed when
the command finishes. The generated payload contains only paths, transforms and
diagnostics. Fatal discovery failures preserve the preceding output file.

## Acceptance and cache behavior

The tool first tries an exact vertex-correspondence rigid fit over at least 100
head-weighted vertices, with maximum residual <=0.1 mm. That path is unchanged.
If indexed correspondence fails, geometric matching can handle independent
vertex order, UV seam splits and small differences between exported meshes.
It produces a distinctly labelled `method: geometric` correction, not an exact
fit. The raw survey's unconstrained approximate results are still not promoted.

Geometric matching uses a material-matched unskinned ground shell and the largest
rigid head-weighted worn shell. Coincident seam vertices are deduplicated, and
proper rigid ICP is started from PCA permutations, fixed axes and animation
reference axes. It requires 100 distinct shell vertices with three-dimensional
spread. Full untrimmed validation then requires:

- Shell nearest-vertex error: <=2 mm maximum, <=0.75 mm at the 95th percentile,
  and <=0.35 mm RMS.
- At least 80% of the ground shell must lie within 2 mm of the rigid worn shell.
  This reverse check rejects a small matching patch on otherwise unrelated
  geometry while allowing ground-only collar geometry.
- Every rigid worn piece is independently checked against the complete ground
  model: <=10 mm maximum, <=7 mm at the 95th percentile, and <=4 mm RMS.
  Small visor/lamp differences cannot disappear into the main shell's average.
- All accepted starting poses must agree within 2 mm of maximum prop-vertex
  displacement. Competing valid orientations are rejected as ambiguous.

Quality metrics, geometry identity, seed counts and pose disagreement are retained
in the JSON. These are bounded nearest-vertex fits, not triangle-surface proofs
or an exhaustive global registration search. Conservative material/coverage gates
can reject otherwise usable helmets. The solver does not deform/rescale meshes,
fix differing accessories, change finger grips or guarantee clipping clearance.
Visual animation review remains necessary for a new helmet family.

Degenerate geometry, non-rigid output matrices, converter warnings, poor matches
and ambiguity remain exclusions. Female model paths are measured independently
when present; the existing runtime selector determines which pair is used.

The reference is the Constellation transform baked into the shipped animations,
not the currently installed Constellation mesh. A replacer therefore cannot
silently move the reference frame for every other helmet.

Each cache identity includes the full model pair, winning NIF and LOD0 mesh
content hashes, converter/DLL hashes, solver source hashes, NumPy/SciPy versions,
exact-only policy, and reference matrix.
Replacing geometry at the same path invalidates its measurement. Unchanged
pairs reuse the result, including review exclusions. Corrupt cache entries are
recomputed. Runtime lookup itself remains path-based and does not hash BA2s;
rerunning the tool after asset changes is required.

A rejected pair is emitted as `disabled: true`. This suppresses a built-in
correction for those same paths,
so a failed replacer measurement cannot quietly reuse vanilla alignment.
Automatic mode then uses its existing instant visibility fallback. An exclusion
is an automatic-fitting decision, not a promise that every manual gesture or
unfitted hip prop will look correct.

The scanner handles winning ARMO/ARMA overrides, deletions, compressed records,
full/small/medium master namespaces, loose files, and GNRL BA2 versions 1–3 with
zlib/uncompressed entries. It considers explicit standalone slot-36 armor with
one helmet addon. Integrated suits, inherited models, race-dependent addon
selection, object-mod geometry swaps and unsupported archive compression remain
outside this milestone. Missing model dependencies and uncertain fits are
reported instead of promoted. Exact shell alignment does not establish grip,
hair, suit or all-angle visual acceptance.

## External file format

Catalogs are read from the fixed folder
`Data/SFSE/Plugins/SuitProtocol/HelmetFits`. No folder is required for ordinary
built-in support. Each actor runtime loads a snapshot during initialization;
these files do not hot-reload with `profiles.json`. Restart the game after edits.

JSON files are read in filename order; later files override earlier model pairs,
and external entries override the compiled table. For example, a hand-authored
`90-my-helmet.json` can override `50-installed.json`. Duplicate normalized pairs
inside one file are errors. The entire directory load is transactional: a bad
file retains the prior snapshot (or built-ins at first initialization) and logs
the failing filename. Files are limited to 16 MiB and 16,384 rows each.

```json
{
  "schema": 1,
  "reference": "constellation-v1",
  "fits": [
    {
      "id": "example-helmet",
      "ground": "clothes/example/helmet_go.nif",
      "worn": "clothes/example/helmet_m.nif",
      "rotation": [1, 0, 0, 0, 1, 0, 0, 0, 1],
      "translation": [0, 0, 0]
    }
  ]
}
```

The example identity transform is a schema illustration, not a usable fit for
an arbitrary model. `rotation` is a row-major 3x3 proper rotation using standard
column-vector math; `translation` is three values in metres, each within +/-2.
The correction is `inverse(baked Constellation headFromGround) * headFromGround`.
Both full model paths must match, ignoring case, slash direction and optional
`Data/Meshes/` prefixes. No basename-only match is used.

To disable a pair, supply `ground`, `worn` and `"disabled": true`; no transform
or ID is needed. Per-form `"profile": "unsupported"` entries in `profiles.json`
still veto fitting. Explicit per-form hip coordinates remain final
placements rather than receiving another automatic correction. Appearance and
attachment cues use loaded corrections through the same route as built-ins.

## Verification

```powershell
python -m unittest discover -s test -p 'test_*.py'
xmake build -y suit-protocol-test
xmake run suit-protocol-test
xmake build -y suit-protocol-fit-check
xmake run suit-protocol-fit-check build/installed-helmet-fits/mod/SFSE/Plugins/SuitProtocol/HelmetFits/50-installed.json
xmake build -y 'Suit Protocol'
```

The native checker exercises stream and directory loading; run it on the
generated mod before adding deliberate overriding files beside its JSON.

2026-10-22 local checks: the Default MO2 profile resolved 15 plugins and 81
standalone records (29 other helmet-slot records excluded). Its 35 model pairs
produced 23 exact corrections and 12 review exclusions; a repeat reused all 35
cached results. All 19 built-in pairs were retained, with maximum rotation
component difference below 1.6e-15 against regenerated source corrections.
The four additional exact pairs were ETES, Scavenged, Armada and Hyperpadded.
This is installed-asset/native-parser verification, not new in-game visual
acceptance. Synthetic mod tests cover new male/female meshes, overrides,
small/medium masters, deletion, archive/loose/MO2 precedence, changed geometry
at the same path, rejection and preservation of output on fatal errors.

Record layouts were checked against [xEdit's Starfield definitions](https://github.com/TES5Edit/TES5Edit/blob/dev-4.1.6/Core/wbDefinitionsSF1.pas).
Separated master namespaces follow the [libloadorder author's engine investigation](https://blog.ortham.net/posts/2024-06-28-load-order-in-starfield/).
Implicit plugin activation was checked against [libloadorder's game settings](https://github.com/Ortham/libloadorder/blob/master/src/game_settings.rs).
Conventional BA2 association follows [Mutagen's archive API](https://github.com/Mutagen-Modding/Mutagen/blob/dev/Mutagen.Bethesda.Core/Archives/Archive.cs).
