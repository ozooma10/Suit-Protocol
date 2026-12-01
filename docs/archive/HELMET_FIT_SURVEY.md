# Base-game helmet fit survey

Run on 2026-10-20 from `hair-only-fade`, using the survey script from `1d191d0`
and assets extracted from the local installation.

The measurements support prototyping **offline transforms per model pair**.
The tested runtime approximation (Constellation rotation plus matching AABB
centres) leaves substantial error even on helmets with verified exact fits:
20.83 mm median maximum vertex error, up to 37.36 mm across 19 distinct exact
pairs. The survey measures seated shell alignment; animation grips and live
handoffs still need separate validation.

## Coverage

| Population | Total | Exact | Approximate |
|---|---:|---:|---:|
| Standalone helmet armor records | 63 | 49 | 14 |
| Distinct ground/worn model pairs | 27 | 19 | 8 |
| Distinct pairs excluding the child Explorer | 26 | 19 | 7 |

All 63 records produced a result; there were no missing files or load failures.
“Approximate” means a computed candidate, not a validated placement. The largest
exact-fit residual is 0.07509 mm.

The input manifest was generated directly from explicit `Starfield.esm`
ARMO/ARMA links, not from an xEdit winning-override export. It selects armor
occupying only slot 36 and includes records marked `NOTPLAYABLE` by EditorID.
There are 26 distinct ground paths and 26 distinct worn paths, yielding 27 pairs
because the child helmet references the adult Explorer ground model.

The helper records 21 exclusions: 16 integrated suits/costumes and five creature
skins occupying additional slots. Starborn suits and the monster costume use
storage-container ground models. DLC, mod overrides, inherited models, and
object-mod model swaps are outside this run.

None of the 63 accepted records supplies a separate female model on the selected
armor addon. Female comparisons therefore remain null. This does not validate
runtime fallback behavior or establish equivalence between body rigs.

## Reference verification

The Constellation check passed over **32,465 rigid head vertices**, with maximum
residual **0.040944 mm**. Its transform agrees with a fresh call to the unchanged
`align_helmet_contact.fit_head_from_ground`: translation difference below
1e-12 mm and rotation difference 0 degrees.

The original `build/helmet-contact/alignment-report.json` was unavailable.
`build/helmet-fit-survey/recomputed-reference.json` explicitly identifies itself
as a new reference computed from current extracted assets; it is not the original
baked report. The full CLI self-test passed against this recomputed reference.
The synthetic approximate fit recovered its known transform to 0.01969 mm /
0.05808 degrees.

The ordinary Constellation ground shell has an identity node transform. The
broken Constellation shell has a nonidentity node transform, which the survey
includes; its maximum exact-fit residual is 0.06895 mm.

## What the spread means

Statistics below count each distinct exact model pair once, avoiding repeated
armor records and excluding approximate fits from these conclusions.

| Measurement, 19 exact pairs | Median | 90th percentile | Maximum |
|---|---:|---:|---:|
| Translation difference from Constellation | 5.36 mm | 36.56 mm | 49.48 mm |
| Rotation difference from Constellation | 0.483 deg | 1.134 deg | 1.438 deg |
| Whole-model AABB auto-fit maximum vertex error | 20.83 mm | 29.86 mm | 37.36 mm |
| Shell AABB auto-fit maximum vertex error | 22.10 mm | 30.17 mm | 37.36 mm |

Across all 63 armor records, the whole-model bounds error median is 22.77 mm.
The 152.58 mm maximum comes from the unsupported child/adult pair and should not
be treated as a verified placement error. Even Constellation itself has a
20.35 mm whole-model bounds error under this centre-matching rule.

The translation differences are large enough that a shared Constellation
transform is not a good universal fit. Rotation differences are smaller for
adult helmets, but centre matching still fails to recover the surface fit.
These numbers evaluate this specific bounds heuristic; they do not evaluate
engine-provided bounds or a different runtime fitting algorithm.

## Approximate cases

| Distinct pair | Maximum residual | Interpretation |
|---|---:|---|
| Space Trucker | 0.042 mm | Same vertex count; indexed correspondence fails but nearest-surface fit is close. |
| Recon | 0.046 mm | Different vertex counts; nearest-surface fit is close. |
| Va'ruun | 0.040 mm | Different vertex counts; nearest-surface fit is close. |
| Groundcrew | 0.038 mm | Different vertex counts; nearest-surface fit is close. |
| Crimson Fleet Charger | 0.949 mm | Small localized residuals; remains approximate. |
| Crimson Fleet Sniper | 0.638 mm | Small localized residuals; remains approximate. |
| Mark I | 20.448 mm | 95th-percentile residual is only 0.030 mm, but outlying geometry requires inspection. |
| Child Explorer, non-playable | 57.637 mm | Child worn shell paired with adult ground model; rigid-fit result is unsuitable. |

The first six are useful candidates for geometry review. Mark I needs inspection
of its unmatched vertices before accepting its transform. The child pair needs a
separate model/scale policy and should be excluded from an adult placement table.

## Reproduction and local evidence

See the [authoring instructions](../../authoring/README.md#preparing-the-installed-base-game).
The preparation helper extracted 52 NIFs and 170 LOD0 meshes (222 files, about
34.9 MB), using base mesh archives followed by `MeshesPatch`. Every extracted
file was checked against its recorded SHA-256.

- `authoring/local/helmets-base-game.json`: armor/addon links, exclusions, plugin
  hash, converter hashes, archive precedence and extracted-file hashes.
- `build/helmet-fit-survey/report.json`: complete survey output.
- `build/helmet-fit-survey/summary.md`: generated armor-record summary.
- `build/helmet-fit-survey/analysis.json`: statistics for distinct model pairs.
- `build/helmet-fit-survey/recomputed-reference.json`: fresh legacy-algorithm reference.
- `build/helmet-fit-survey/constellation-self-test.json`: real-asset fit checks.
- `build/helmet-fit-survey/self-test.log`: successful synthetic and real-asset CLI checks.
- `build/helmet-fit-survey/preparation.log` and `survey.log`: extraction and fit logs.

All extracted game assets and converter binaries remain in ignored local/build
directories. This work changes authoring tools and documentation; no runtime
profiles, AFs, game files or MO2 payloads were changed.
