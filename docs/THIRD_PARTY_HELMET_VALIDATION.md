# Published third-party helmet validation

This is the retained **earlier exact-only/fallback test**. The subsequent
[geometric matching and animated acceptance](GEOMETRIC_HELMET_VALIDATION.md)
supersedes its support limitation for these four published helmets.

Tested locally on 2026-10-22 with Starfield 1.16.244.0, the production Suit
Protocol DLL validated in `INSTALLED_HELMET_VALIDATION.md`, and the disposable
male-player QASmoke fixture. This is a real published mod, not the private mesh
fixture used in the earlier acceptance run.

## Result

**Discovery fixed; exact automatic fitting excluded; automatic instant fallback
passed in game for all four helmets.** This is not a successful third-party
fitted-animation test. No approximate correction was promoted to make it pass.

Installed unmodified downloads:

- [Alternate UC Pilot and UC Vanguard Helmet — Standalone and Replacer](https://www.nexusmods.com/starfield/mods/12556),
  rezmorgan, standalone craftable-visors file 1.02 (Nexus file 47738).
- [Faction Requisition Kiosks](https://www.nexusmods.com/starfield/mods/9012),
  SkinnyPig2, 2.0.0, required by the helmet plugin's actual master list.

The helmet ZIP SHA-256 is
`1D9DFFFF12F32E6DEBBEB996086967CE6CBA4DDB6C1D64E96320A7F7D106CB7B`,
matching the file hash linked by the author's Nexus download page.
Helmet ESM SHA-256:
`26846483C95B597807C3F8398424DB949590F73A15E4132BAFC4F3E8421AE3A0`.
Kiosks ESM SHA-256:
`6CDE265F5579F17B7642C13C9697DBB6413A9EEE7775382EBFBC526A68DE67C1`.

The mods remain in `MO2/mods/Alternate UC Pilot Helmet - rezmorgan/` and
`MO2/mods/Faction Requisition Kiosks - SkinnyPig2/`. The normal profile was not
enabled or changed for this test. Private copies were enabled together in the
owned test profile and removed with that profile after the game stopped.

## Fixed FormID resolution

The helmet ESM is small-master flagged (`0x101`), but its own armor/addon records
still use full-style IDs, for example `01000818` and `0100081B`. Its dependencies
include full, small and medium masters. The previous parser rejected those IDs
because it only allowed local IDs in the plugin's declared namespace.

The parser now checks the relevant master namespace first. An index that does
not identify a master resolves to the current plugin, masked using that plugin's
actual scale. This matches the engine behavior documented in the
[esplugin investigation, June 23 comment](https://github.com/Ortham/esplugin/issues/42).
The regression covers converted small-master records, an external override of
their addon, and owner-scale masking. All 17 helmet Python tests passed.
Main checkout commit: `5011258`.

## Why the exact-only run excluded these meshes

All four model pairs fail the existing exact-correspondence requirement. The
Ace Pilot shell has 20,822 ground vertices and 21,154 worn vertices, of which
19,223 are fully head-weighted. The worn model also separates its visor and
other pieces differently. This is outside the first milestone's exact rigid
vertex-correspondence solver.

A diagnostic approximate registration of the Ace Pilot shell measured 1.579 mm
maximum nearest-vertex residual, 0.238 mm RMS and 0.417 mm at the 95th percentile.
Applying that same diagnostic pose to other rigid worn pieces gave maximum
nearest-vertex residuals of 6.359 mm for the flashlight and 5.323 mm for the visor.
These are diagnostic point-cloud measurements, not a proof of optimal surface
alignment or an approved fit. They do not meet the current 0.1 mm exact criterion.
The approximate result was neither installed nor accepted automatically.

Supporting this mesh layout needs a separate geometric/surface correspondence
method with confidence and ambiguity checks, followed by hand/hip animation
review, or a reviewed authored correction. Loosening the exact threshold would
not establish that support.

## In-game evidence

The normal installed scan, with both actual plugins and their BA2s, generated
23 exact corrections and 16 exclusions, including the four published helmets.
The native catalog validator accepted all 39 entries. The game log independently
confirmed loading 39 external model pairs.

| Helmet | Local ID | Runtime ID in this run | Observed result |
|---|---|---|---|
| UC Vanguard B | 000809 | FE007809 | instant hide/show passed |
| SysDef B | 00080F | FE00780F | instant hide/show passed |
| SY-920 B | 000813 | FE007813 | instant hide/show passed |
| UC Ace Pilot B | 000818 | FE007818 | instant hide/show passed |

Each case verified the actual equipped FormID and editor ID, no selected model
correction, `NO_FITTED_PROFILE` with `fitted=false`, the vanilla preference change,
and settled unsealed/sealed states. No helmet scene, correction application,
appearance cue or runtime error occurred during the fallback cycles. All eight
worn/hidden captures were inspected: each published helmet visibly equips, and
each hidden state restores the head/hair without a floating helmet prop.

Runtime IDs are load-order dependent. These values must not be reused blindly.
Female actors, companions, material modifications at a workbench, manual
gestures, grips and animated placement are not accepted by this test.

Artifacts:

`build/third-party-helmet-game/artifacts/20261022-182043-607-SuitHelmetFits/`

- `142225776-installed-helmet-exclusions.json` and `.log`: four native passes.
- `visual-review.json`, `third-party-visual-review.jpg`, eight original PNGs.
- `fit-report.json`, `50-installed.json`, `payload.json`, `mod-provenance.json`.
- `session.json`, fixture identity, copied logs and final cleanup report.
- `142148947-installed-helmet-exclusions.*`: retained initial test assertion
  failure; it expected the newer "profile placement" label while the deployed
  production DLL says "legacy placement". The assertion now checks absence of
  a model fit independently of that wording.

Session: `D09F6A16-0E03-4430-949E-F0DF425157DD`, owned PID 9616. All temporary
MO2 directories were cleaned after stopping it. Source saves and mod assets
were not modified or committed. No DLL change was needed for the parser fix.

## Repeat

For this historical negative test, use an exact-only generated catalog. The
ordinary default now includes geometric matching, so it no longer produces the
four exclusions described above. The test used `Test-HelmetFits.ps1` with both plugin files and
BA2s in its supplied Data root, both filenames in `-HelmetPlugins`, the selected
canonical armor in `-HelmetRecord`, and `-ExpectExcluded`. Without that switch
the runner requires a successfully generated fit.

Run `test/game/Run-InstalledHelmetExclusions.ps1 -BenchDirectory ... -CasesPath ...`.
The cases JSON is an array of `{ "form": "plugin.esm|000818", "formId": "FE007818" }`
objects, with runtime IDs resolved for the actual session. Review captures, then
stop/finish under the same bench context. This negative acceptance runner must
not be described as successful automatic fitting.
