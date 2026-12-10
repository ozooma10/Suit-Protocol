# Authoring scripts

Offline Python tools that regenerate the shipped data. One-off previews,
rejected experiments and the retired Blender workflow live in
[experiments/](experiments/README.md); builders that only reproduce earlier,
since-superseded Lin clips live in [history/](history/README.md).

## Regenerating shipped files

Run from the repository root. Motion builders also need the private inputs and
local dependencies described below (rig, CALUMI, native importer, alignment
report from `align_helmet_contact.py`); CLI `--help` works without them.

| Shipped file | Regenerate with | Source and notes |
| --- | --- | --- |
| `dist/OSF/SuitProtocol/Animations/helmet_held_to_head.af`, `helmet_head_to_held.af` | `python authoring/refine_helmet_clearance.py --preview --mesh-converter <MeshConverter.py>`, then copy the AFs from `build/helmet-clearance/` | Sources pinned at Git `0f6d544`. No promote flag; reuse only the AFs, not the scene sidecar. |
| `Animations/helmet_held_to_stow.af`, `helmet_stow_to_held.af` | `python authoring/fit_helmet_hip.py`, then copy the AFs from `build/helmet-hip-placement/` | Sources pinned at Git `2c23b29`. Default rig `authoring/local/human_skeleton.rig` (copied there by `experiments/build_blender_scene.py`) is a weak dependency; override with `--rig` or `SUIT_AF_RIG`. |
| `Animations/helmet_held_to_head_heller.af` | 1. `authoring/clip_native_animation.py` crops `animstart_heller.af` F2510-2632 into `authoring/local/mq101-helmet-equip/`<br>2. `authoring/prepare_mq101_preview.py` fits/rebases it to `.../Data/OSF/SuitProtocolPreview/heller_helmet_equip_preview.af`<br>3. `authoring/build_motion_variations.py --promote` | Step 3's input is a private file pinned by SHA-256 (not Git); steps 1-2 are needed only when it is absent. Crop/handoff frames: `local/mq101-helmet-equip/README.md`. |
| `Animations/helmet_stowed_to_head*.af` (4 files: Belt/Tucked × Lin/Heller) | `python authoring/build_continuous_equip.py --stage` | Synthesizes single-clip continuous hip-to-head equips from the shipped unstow + Lin/Heller clips (exact C1 sweep + left-hand catch + preserved equip tail). |
| `Animations/helmet_hold.af` | none | Converted Read the Room asset (see `THIRD_PARTY.md`); no generator in this repository. |
| `dist/OSF/SuitProtocol/suitprotocol.osf.json` | `python authoring/build_variation_scenes.py` (`--check` verifies) | Derives the two Heller equip scenes and foley cues from the five base scenes; other edits follow [SCENE-CONTRACT.md](SCENE-CONTRACT.md). |
| `dist/Sound/OSF/SuitProtocol/helmet_unequip_foley.wav` | `python authoring/build_removal_foley.py --sources <dir> --ffmpeg <ffmpeg.exe> --stage` | Hash-checked vanilla audition snippets; see [Removal audio](#removal-audio). |
| `dist/Sound/OSF/SuitProtocol/helmet_stow_foley.wav`, `helmet_unstow_foley.wav` | `python authoring/build_handling_foley.py --sources <dir> --ffmpeg <ffmpeg.exe> --stage` | Same sources; regenerate the scene document afterward. |
| `dist/Sound/OSF/SuitProtocol/helmet_unequip_foley_1p.wav` | `python authoring/build_first_person_foley.py` (`--check` verifies) | Cut from the two shipped removal and stow WAVs to the first-person idle's joins; rerun after either changes. |
| `src/Core/HelmetModelFits.generated.h` | `python authoring/build_helmet_model_fits.py` (`--check` verifies) | From `helmet-model-fits.json`; `verify_helmet_model_fits.py --mesh-converter <...>` checks it against local assets. |
| Installed-helmet fit catalog (`SFSE/Plugins/SuitProtocol/HelmetFits/50-installed.json`, user-generated, not in `dist/`) | `python authoring/fit_installed_helmets.py --data <Data> --mesh-converter <...>` | Writes a Data-root mod under `build/installed-helmet-fits/mod`; see [installed helmet corrections](../docs/MODDED_HELMETS.md). |

## Helmet animation sources

The tucked rear-right hip candidate is generated with
`python authoring/fit_helmet_hip.py`. It fits the existing pickup/release clips
to the shipped profile without changing grip, carrier tracks or cue timing.
See [hip placement and validation](../docs/archive/HELMET_HIP_PLACEMENT.md).

For current behavior, see [SCENE-CONTRACT.md](SCENE-CONTRACT.md). The six shipped
`.af` files are authored inputs. Read the Room conversions and the locally derived
Lin equip/removal motion are credited in `THIRD_PARTY.md`; old salute spikes and Studio route exports are not
the current animation set.

`build_motion_variations.py` generates the fitted Heller equip from its pinned
private source. Use `--preview` with `--mesh-converter` for an offline helmet-shell
view, and `--promote` to copy the validated Heller AF into dist.
`build_variation_scenes.py` regenerates the two Heller equip scenes from the five
base scenes; `--check` verifies synchronization.
See [motion variations](../docs/MOTION_VARIATIONS.md) for reproduction and live-test gaps.

The current contact AFs include the higher-arc clearance pass. Run
`python authoring/refine_helmet_clearance.py --preview --mesh-converter path/to/MeshConverter.py` to regenerate both from
the accepted clips pinned in Git. This adjusts arm rotations, preserves the
source hand grips and seated fit, and produces the F62-69 removal / F65-71 equip
hair cues. See [clearance refinement](../docs/archive/HELMET_CLEARANCE.md). The older
Lin builders in [history/](history/README.md) reproduce the baseline before this final pass.

The motion builders share `af_motion.py` and `rigid_math.py`. Set `--tools`,
`--rig`, `--calumi`, `--importer`, and `--alignment` to select local dependencies;
the preview/integration builders also accept `SUIT_AF_TOOLS`, `SUIT_AF_RIG`,
`SUIT_CALUMI`, `SUIT_AF_IMPORTER`, and `SUIT_ALIGNMENT` as defaults. Tools and
CALUMI default to the sibling `glb2af` checkout (`SUIT_GLB2AF` overrides it).
Mesh preview accepts `SUIT_MESH_CONVERTER`. The rig and alignment report must
match the pinned private inputs. CLI help and the offline motion tests work
without these dependencies. Full regeneration still requires the private AFs,
rig, extracted geometry, and native importer.

Scene sidecars from `refine_helmet_clearance.py` retain retired hair cue IDs,
because it rewrites the scene pinned at its source commit; reuse only its AF
output. Edit current fade cues in the shipped
scene document under the scene contract, rather than promoting those sidecars.

The historical Blender tools (`build_blender_scene.py`, `retime_helmet_handoff.py`,
`export_suit_preview_glb.py`) are in [experiments/](experiments/README.md); they
are not build or packaging steps.

Private inputs live in `authoring/local-assets/` and `authoring/local/`. Game
geometry must come from the user's installation and is not a release asset.
The generator, route export/manifest/overlay, and sidecars were removed because
current Animation no longer consumes them. Edit the scene JSON directly and run
the core suite; visual acceptance remains a separate game session.

`align_helmet_contact.py` produced the previous removal and equip
clip. It derives the ground-model-to-head transform from matching Constellation
shell vertices and the worn NIF's skin binding, then replaces only the packed
`R_AnimObject1` track. See [contact alignment](../docs/archive/HELMET_CONTACT_ALIGNMENT.md)
for inputs, reproduction, and the remaining live acceptance gate.

`clip_native_animation.py` crops locally extracted native AF motion with sparse-key
boundary interpolation, original timing, source/output hashes, and a round-trip
motion comparison. It also runs the OSF native AF importer and can render a skeletal
preview. The MQ101 Lin/Heller equip candidates and their exact crop/handoff frames
are documented in `local/mq101-helmet-equip/README.md`. They are private authoring
inputs.

- `prepare_mq101_preview.py` fits the native carrier to Constellation and rebases
  it onto `R_AnimObject1`; the isolated console preview remains available. Its
  fitted Heller output is the SHA-pinned input of `build_motion_variations.py`.
  Its fitted Lin output fed the historical Lin equip and removal builders,
  `history/integrate_lin_equip.py` and `history/prepare_lin_removal_preview.py`;
  see [history/](history/README.md) for their cues, frames and backups.

## Helmet fit survey

For an installed load order, use `fit_installed_helmets.py` to discover winning
modded models and generate loadable corrections. See
[installed helmet corrections](../docs/MODDED_HELMETS.md) for MO2/direct-install
commands, cache behavior, the JSON contract and acceptance limits. The survey
workflow below remains available for manual investigations.

`survey_helmet_fits.py` measures, for every helmet in a manifest, the rigid
`headFromGround` transform that maps the ground model (`*_go.nif`, the Clone3D used
for the hand prop and hip proxy) onto the worn shell in `C_Head` space. It extends
the Constellation fit used for the head-contact AFs (`fit_head_from_ground` in
`align_helmet_contact.py`) to arbitrary helmets, so the choice between an exact
offline fit table and a runtime bounds auto-fit can be made from data. It is
offline only: it reads nothing from BA2s or plugins and changes no runtime files.

How each fit is made:

- **Worn shell.** The skinned geometry with the most vertices weighted more than
  0.999 to `C_Head`. Material names are not used to pick it.
- **Exact.** If a ground geometry has the same vertex count, the script runs a
  Kabsch fit over those vertices and composes it with the worn `C_Head` skin
  matrix. The result is accepted when the maximum residual is within
  `--exact-tolerance-mm` (default 0.1).
- **Approximate.** Otherwise the script starts from centroid + PCA alignment (plus
  identity and the reference rotation as extra starts). It refines with trimmed
  ICP, then point-to-plane ICP using the worn normals. The result is flagged
  `approximate`, and the residual comes from a worn-to-ground nearest-neighbour
  check.

Inputs:

- **Assets.** A local-assets style folder (`nif/`, `geometries/`). NIF paths from the
  manifest are resolved relative to it, with or without `Meshes\`, falling back to a
  unique file name anywhere under it. Geometry embedded in a NIF (common in modded
  files) is also read.
- **Manifest.** JSON (a list, `{"helmets": [...]}`, or an object keyed by EditorID)
  or CSV/TSV/semicolon-separated text from an xEdit export. Column names are matched
  without regard to case or punctuation:
  - `EditorID` and/or `FormID`
  - `Ground` (also `World Model`)
  - `Worn Male` (also `Male`, `Biped Male`)
  - `Worn Female` (optional)

  ```csv
  EditorID,FormID,Ground,WornMale,WornFemale
  Clothes_Example_Helmet,0001ABCD,Clothes\Example\example_helmet_go.nif,Clothes\Example\example_helmet_m.nif,Clothes\Example\example_helmet_f.nif
  ```

```powershell
# MeshConverter.dll must be beside this Python wrapper.
$converter = 'path/to/MeshConverter.py'
python authoring/survey_helmet_fits.py `
  --manifest authoring/local/helmets.csv `
  --assets authoring/local-assets `
  --mesh-converter $converter
```

`--reference` selects the helmet the deltas are measured against. It accepts an
EditorID, a FormID or a ground NIF name, and defaults to
`spacesuit_constellation_helmet_go.nif`. `--reference-report` instead uses the
`headFromGround` already baked into the AFs, and the summary records how far the
recomputed Constellation fit is from it. Add
`--reference-report build/helmet-contact/alignment-report.json` only when that
original report is available. Without it, the reference is computed from the
extracted Constellation pair.

The script writes `build/helmet-fit-survey/report.json` and `summary.md`. Each
helmet's male and female fit records:

- method and residual
- `headFromGround`, and its delta from the reference (`relativeToReference`): the
  correction to apply in prop space, as millimetres and axis-angle degrees
- worn AABBs in `C_Head` space (rigid shell, whole shell geometry, all head-skinned
  geometry) and ground shell/model AABBs
- the error of a bounds auto-fit (reference rotation plus AABB centre matching)
- the male/female difference and the mesh paths

The summary gives:

- the exact share
- the rotation and translation spread (from the reference and from the mean)
- groups of forms that share ground or worn mesh paths
- the number of distinct fits (1 mm / 0.1°)
- every file that was missing

A first run with only the NIFs extracted lists the exact `geometries/<hash>.mesh`
files still needed.

`--self-test` first runs synthetic checks, which need only numpy. With
`--mesh-converter`, it then reproduces the known Constellation result from
`spacesuit_constellation_helmet_go.nif` and `spacesuit_constellation_helmet_m.nif`:
an exact fit over 32,465 vertices with a residual of at most 0.1 mm. Given
`--reference-report`, it also checks that result against the baked
`headFromGround`. It exits with code 2 and names the files it needs when they
are absent.

### Preparing the installed base game

`prepare_helmet_survey_assets.py` can supply the inputs without an xEdit export.
It reads explicit ARMO/ARMA links in `Starfield.esm`, selecting standalone helmets
whose only occupied slot is 36. It extracts the linked ground/worn NIFs and their
LOD0 `.mesh` files from the base mesh archives, with `MeshesPatch` taking
precedence. Existing local assets must match the archive bytes; use a fresh
`--assets` directory if they differ.

```powershell
python authoring/prepare_helmet_survey_assets.py `
  --data 'path/to/Starfield/Data' `
  --mesh-converter $converter
python authoring/survey_helmet_fits.py `
  --manifest authoring/local/helmets-base-game.json `
  --mesh-converter $converter
python authoring/survey_helmet_fits.py `
  --self-test --mesh-converter $converter
```

The manifest records source archives, extracted-file hashes, accepted armor/addon
links, and skipped records. Integrated suits such as Starborn armor use container
ground models, so they are listed as exclusions. This snapshot includes explicit
non-playable helmet records but excludes DLC, mod overrides, inherited models and
object-mod model swaps. Use an xEdit manifest for a particular load order.
Absent female model fields remain unspecified; their absence does not establish
female runtime fallback behavior or prove male/female equivalence.
The runtime now uses the separately verified native sex-aware ARMA selector;
when that selector returns an existing measured path, the same geometry fit
can apply. See [female validation](../docs/archive/FEMALE_HELMET_VALIDATION.md).

Survey statistics are weighted by armor record. Shared models therefore repeat
in the headline numbers; use distinct model pairs when assessing geometric
coverage. An approximate fit reports an estimate, even when its residual is
small. Large residuals require inspecting the selected geometry before using
the transform.

The [2026-10-20 base-game findings](../docs/archive/HELMET_FIT_SURVEY.md) record the
completed 63-record survey, distinct-pair statistics and remaining limitations.

### Shipping verified model alignment

`helmet-model-fits.json` retains the 19 exact male model pairs, their measured
head transforms, residuals and input hashes. It contains no game geometry.
`build_helmet_model_fits.py` generates the native lookup header from that source:

```powershell
python authoring/build_helmet_model_fits.py
python authoring/build_helmet_model_fits.py --check
python -m unittest discover -s test -p test_helmet_model_fits.py -v
python authoring/verify_helmet_model_fits.py --mesh-converter $converter
```

The last command needs the original local assets and checks the compiled float32
corrections against their actual vertices. The other checks need only numpy.
Regenerate when measurements change. The native and Python suites verify that
every base-scene attach has exactly one same-frame fit/appearance cue and retains
an identity attachment, including reattachments of an existing prop.

To refresh measurements deliberately, pass `--survey
build/helmet-fit-survey/report.json --manifest
authoring/local/helmets-base-game.json` to the generator. Import accepts only
exact vertex fits with a maximum residual of 0.1 mm and at least 100 rigid
vertices. Approximate results cannot be promoted by this path.

`inspect_helmet_fit.py --mesh-converter $converter --plot` investigates Mark I,
checking its outliers against all ground triangles and saving the numeric
report and projection plot under `build/helmet-fit-survey/mark1`. The resulting
surface mismatch keeps Mark I out of the shipped table.

### Removal audio

`build_removal_foley.py --sources <vanilla-audition-directory> --ffmpeg <ffmpeg.exe>`
assembles short forward-playing vanilla helmet snippets against the pinned removal
animation. It validates the original source hashes, filters and fades edit edges,
and anchors reach/contact/release/lining/lowering peaks at F30/F55/F63/F75/F107.
The 4.7-second mono WAV now peaks at -12 dBFS (+8 dB after the quiet-removal report).
Audition audio, separated contact and
movement stems, and the source/timing receipt go under `build/helmet-removal-foley-20261023`.
Add `--stage` to copy the identical WAV into `dist/Sound/OSF/SuitProtocol/helmet_unequip_foley.wav`.
Run `build_variation_scenes.py` afterward to start it at F0 in both removal paths;
the actual helmet handoff remains F63. Keep the leading silence: cueing this file
at the release frame would delay the entire sequence. Offline alignment does not
establish in-game latency or spatial balance. The rejected reversed-recording
experiment (`experiments/build_removal_audio.py`) is described in
[experiments/](experiments/README.md#audio-experiments).

`build_handling_foley.py` accepts the same source/FFmpeg options and adds the
short pickup/stow tracks. Add `--stage`, then regenerate the scene document.
The offline motion/sound comparison preview is `experiments/build_sound_comparison.py`;
see [comparison and reproduction](../docs/archive/HELMET_AUDIO_COMPARISON.md).

## Experiments

### Constellation removal grip

`constellation-unequip-grip.json` records each palm's pose in helmet space at
the frame 63 handoff, its wrist-relative pose and the sampled glove vertices.
Frame 62 is the matching inspection frame with the helmet still worn. Both
transforms use metres and WXYZ quaternions. The roll, tilt and shift values
define the first wrist fit. `surfaceContact` then adjusts each wrist and
the base and middle joints of each finger against the shell. Its outward
clearance keys give each hand room to pass the raised details between contact
poses. `lastWornHelmetFromPalm` records the resulting frame 62 palm targets.

Run `python authoring/bake_constellation_grip.py --rig PATH_TO_HUMAN_SKELETON_RIG`
to rebuild the AF under `build/constellation-grip`. The recipe includes
the source and baked SHA-256 hashes. This AF is a reference for comparing
the shared gameplay clip against the approved Constellation motion.

### Helmet Studio grip catalog

[`helmet-grips/index.json`](helmet-grips/index.json) indexes the 56 other
loadouts in the inspection save by armor form, worn mesh (in the linked
recipe), and shared editor IDs. Each recipe contains both anatomical palms'
transforms at the last worn frame (62) and handoff (63), along with the
wrist and finger animation keys, clearance keys, geometry hashes, and
reviewed clip hash. Translations are in metres and rotations use WXYZ
quaternions. Use each recipe's `basis` when interpreting `helmetFromPalm`.
The catalog uses the same male reference glove and palm patches as the
Constellation calibration.

Run `python authoring/bake_helmet_grips.py --rig PATH_TO_HUMAN_SKELETON_RIG`
to reproduce the 56 studio AFs in `build/helmet-grips/HelmetReview`.
Append `--id h35` to rebuild only Mark I. Each output is checked against its
reviewed SHA-256. Apparel, integrated suits, and NPC gear use studio shell
mounts for the frame-62 comparison. The Monster Costume recipe preserves
the failed candidate for inspection. These bakes serve as comparison references.
Gameplay and the live studio use the shared clip and the generated grip
library. See the [Helmet Studio author guide](../docs/HELMET_GRIPS.md).

### Face clearance

The face-clearance experiments (2026-10-27 first pass, rejected second pass and
the rejected 2026-10-28 small-adjustment retry), their reproduction commands and
measurements are documented in
[experiments/README.md](experiments/README.md#face-clearance-experiment-2026-10-27).
