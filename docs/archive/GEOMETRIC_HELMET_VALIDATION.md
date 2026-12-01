# Geometric helmet fitting validation

Local acceptance on 2026-10-22, Starfield 1.16.244.0, using the published
rezmorgan standalone craftable-visors helmet mod 1.02 and Faction Requisition
Kiosks 2.0.0. Download provenance and unchanged plugin hashes are retained in
[the earlier exact-only test](THIRD_PARTY_HELMET_VALIDATION.md).

## Geometry matching

The installed-helmet fitter now tries guarded geometric registration when exact
indexed correspondence fails. It matches a material-identified rigid shell,
deduplicates seam vertices, tries multiple rigid orientations, and validates
untrimmed shell distances, reverse coverage, each rigid accessory and competing
poses before emitting a correction. It never rescales or deforms the prop.
The exact path still requires at most 0.1 mm error. See
[the acceptance gates](../MODDED_HELMETS.md#acceptance-and-cache-behavior).

This handles the published mod's independent vertex layouts and differently
split pieces. Its ground shell has 20,822 vertices; the worn shell has 21,154,
with 19,223 fully head-weighted vertices (12,567 distinct rigid positions).
All four published model pairs independently produced the same correction:

| Measurement | Result |
|---|---:|
| Shell maximum nearest-vertex error | 1.598 mm |
| Shell RMS error | 0.2185 mm |
| Shell 95th percentile | 0.4065 mm |
| Ground shell within 2 mm | 92.13% |
| Flashlight maximum error | 6.365 mm |
| Visor maximum error | 5.310 mm |
| Accepted starting poses | 3 |
| Disagreement between accepted poses | 0.000 mm |

The correction relative to the baked Constellation animation frame translates
approximately (-0.0183, -0.7830, 3.5823) mm and rotates about 0.5 degrees around X.
The JSON retains the complete matrix, geometry identity and quality measurements.
Small exported accessory differences remain in the original assets; these
measurements do not claim exact surface equivalence or solve finger clearance.

The private installed scan produced 23 exact and 6 geometric corrections, with
10 remaining exclusions. Four geometric pairs are this mod. Recon and Space
Trucker also met the numerical gates but were not exercised in this game run
or included in the mod-specific deployment.

## Automated checks

`python -m unittest discover -s test -p 'test_*helmet*.py'` passed all 25 tests.
The eight new cases cover independent indexing/seam splits, scales, reflections,
outliers, symmetric ambiguity, mismatched accessories, partial overlap,
degenerate/warning inputs, publication validation and policy-specific caching.
Both the complete generated catalog (29 corrections, 10 exclusions) and the
four-entry mod-specific catalog passed the actual C++ runtime catalog loader.

The geometric solver needs NumPy and SciPy from `authoring/requirements.txt`.
Without SciPy, exact matching continues and geometric candidates are excluded
with an installation hint. `--exact-only` retains the original policy. Dependency
versions, matching policy and solver source hashes participate in cache identity.

## Initial in-game acceptance

This initial run used the same production DLL as the earlier exact-only acceptance:
`86C60046AD4B24C3CCDE6FA4732252AC1F9044889847BDA9131675D609C8C1A8`.
The native console mailbox and WGC capture run locally through MO2 + SFSE, using
the owned private male-player QASmoke fixture. No keyboard/focus automation or
normal save is used.

Run: `20261022-183818-657-SuitHelmetFits`.
Session: `14E4B674-A3F7-472B-AD5B-3471037B900E`, owned PID 17656.
Artifacts: `build/geometric-helmet-game/artifacts/20261022-183818-657-SuitHelmetFits/`.

**Passed native checks and sampled visual review:** 17 scenes, 41 verified
correction applications, 16 motion sequences containing 256 sampled frames,
and 12 worn/stowed endpoint captures. No runtime/scene-contract/prop-update errors
occurred in the checked cycles.

| Helmet | Runtime ID in this private load order | Generated fit ID |
|---|---|---|
| UC Vanguard B | FE007809 | installed-d8da74ded2ea5e95 |
| SysDef B | FE00780F | installed-ab56cb8c0b9dabbc |
| SY-920 B | FE007813 | installed-ff41ef178905b999 |
| UC Ace Pilot B | FE007818 | installed-ec8ae2a807e4e428 |

All four variants plus Constellation and Deimos passed removal through the held
phase to stow and re-equipping from stow. Ace Pilot additionally passed automatic
removal, the hip-to-held-to-hip hold cycle, automatic equip, and countermanding
removal while held to return directly to the head. All five helmet scene routes
were exercised. Actual equipped armor/editor IDs, selected correction IDs, actor
IDs, scene handles, correction application counts and settled states were checked.

Visual inspection covered every contact-sheet frame and all rear-view stow
endpoints. Models moved coherently between head, hands and hip; no floating,
duplicated or visibly misoriented props were observed. The hold reversal returned
to the equipped model. These sampled views establish this male player's tested
configuration, not every-frame/all-camera clearance, custom finger grips, female
actors, companions, workbench material variants or other bodies/suits.

Evidence includes `144239026-installed-helmet-cycles.json` and `.log`, the copied
runner/cases, `visual-review.json`, 16 `*-sheet.jpg` files, the combined
`worn-and-stowed-review.jpg`, original PNGs, generated catalog/report and session
identity. The full test catalog SHA-256 is
`8AC8D77D660A956C8374643C800A967F883EB7E2407F37CC22A56C3697E0C2A4`.

Two test infrastructure issues were fixed and retained as evidence: preflight
accessed an optional `disabled` key under StrictMode; the expanded case validator
used an invalid PowerShell match operator. They were corrected before the passing
cycles. The failed preflight run `20261022-183617-910-SuitHelmetFits` and the parser
failure log remain available. No runtime DLL change was needed.

## Deployment

The four tested entries were copied byte-for-byte from the generated catalog into
`MO2/mods/Alternate UC Pilot Helmet - rezmorgan/SFSE/Plugins/SuitProtocol/HelmetFits/40-uc-pilot-raised.json`.
Deployed file SHA-256:
`5066170DA86517AC6A22B64A9307D04221220F738D784F90BB38D917BA77B6E4`.
The deployed file passed the native catalog validator. Its `40-` prefix allows a
later regenerated `50-installed.json` to supersede it after asset changes.

The normal Default profile remains unchanged; both downloaded mods remain
installed but were enabled only in the isolated test profile. The production
DLL, existing generated catalog and profiles configuration were preserved.
The generated correction is ready when the helmet mod and its dependency are
enabled. Regenerate after changing helmet assets at these model paths.

The owned game was stopped after acceptance, and all four registered temporary
MO2 directories were removed. Native results, visual review and failure evidence
remain in the artifact directory. The downloaded mod assets and source save were
not modified or committed.

## Focused current-build recheck (2026-10-22)

The newer deployed production DLL, including the settings/API cleanup and local
performance changes, passed a fresh test of **UC Ace Pilot B only**. Its SHA-256 is
`2E8CC316F6DA52B4BA51A3DB3C06C3B6240417DF00C5943053E0BB094A887082`.
The local performance changes were already present and remained uncommitted;
the DLL hash identifies the tested payload independently of the runner revision.

Run: `20261022-201811-367-SuitHelmetFits`.
Session: `3C0789A8-4FE1-4ABF-89BA-BD4713F0B362`, owned PID 53088.
Runner revision: `ee829eb59386841297dfa3ea84cc0a7b086ded75`.
Artifacts: `build/modded-current-game/artifacts/20261022-201811-367-SuitHelmetFits/`.

The selected armor was
`ucpilothelmetraised_craftablevisors_rezmorgan.esm|000818`, editor ID
`Spacesuit_UCPilot_Helmet_AcePilot_B`. Its runtime ID was `FE007818`, resolved from
this private session's load order. Automatic generation accepted fit
`installed-ec8ae2a807e4e428`; the selected generated row exactly matched the installed
`40-uc-pilot-raised.json` row. The regenerated full catalog also matched the earlier
catalog hash recorded above.

**Passed native checks and sampled visual review:** 7 scenes, 16 verified correction
applications, six motion sequences containing 96 sampled frames, and two
worn/stowed endpoint captures. Manual removal/re-equip, automatic removal/equip,
the hold cycle and held-to-head reversal exercised all five scene routes. The
native runner verified the equipped armor, correction selection and settled
states, with no runtime, scene-contract or prop-update errors in the checked cycles.

Every contact-sheet frame and both endpoints were inspected. Placement remained
coherent at the head, in the hands and on the hip; no floating, duplicated or
visibly misoriented props were observed. No runtime correction was needed. This
was the private male-player QASmoke fixture at 1920x1080; sampled captures do not
establish every-frame, all-camera or fine finger clearance. Other helmet variants,
female actors, companions, and normal-profile settings-menu/hotkey UI behavior
were outside this focused run.

Evidence includes `162038351-installed-helmet-cycles.json` and `.log`, the copied
runner and single-case manifest, `selected-case.json`, `resolved-load-order.json`,
`visual-review.json`, six `*-sheet.jpg` files, `modded-worn-and-stowed.jpg`, original
PNGs, generated catalog/report and payload hashes. The owned game was stopped;
cleanup recorded `removed`, and all four temporary MO2 directories were verified
absent. The normal profile and source save were preserved.

## Repeat

Use `tools/Test-HelmetFits.ps1 -Action Start` with a private fixture, the original
Data-root plugin/BA2 payload, `-HelmetPlugins` containing both masters in a real
PowerShell string array, `-HelmetRecord` selecting the canonical armor, and the
matching MeshConverter. Do not use `-ExpectExcluded` for this positive test.
Resolve runtime IDs against that session's actual load order.

Run `test/game/Run-InstalledHelmetCycles.ps1 -BenchDirectory ... -HelmetFormId ...`.
The default exercises only the selected helmet. `-IncludeVanillaControls` adds
Constellation and Deimos when a regression comparison is explicitly needed.
Optional `-AdditionalCasesPath` takes an array of `{ "form": "plugin.esm|000809",
"id": "FE007809", "name": "raised-000809" }` entries. The primary modded case runs
last and exercises the extra automatic/hold/reversal paths; additional cases run
the removal and re-equip cycle. Review captures before reporting visual success,
then use the bench entrypoint's Stop action to finish and remove its registered
temporary MO2 directories.
