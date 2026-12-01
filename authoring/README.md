# Helmet animation sources

The tucked rear-right hip candidate is generated with
`python authoring/fit_helmet_hip.py`. It fits the existing pickup/release clips
to the shipped profile without changing grip, carrier tracks or cue timing.
See [hip placement and validation](../docs/HELMET_HIP_PLACEMENT.md).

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
hair cues. See [clearance refinement](../docs/HELMET_CLEARANCE.md). The older
builders below reproduce the baseline before this final pass.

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

The Python helpers are retained as historical Blender tools, not build or
packaging steps. They may need path updates before reuse:

- `build_blender_scene.py`: assembles the Constellation suit/helmet reference from locally extracted NIF/mesh assets and the earlier control rig.
- `retime_helmet_handoff.py`: retimes the earlier head handoff action in memory.
- `export_suit_preview_glb.py`: exports preview meshes for the retired Studio workflow; source material, not a supported live-game integration.

Private inputs live in `authoring/local-assets/` and `authoring/local/`. Game
geometry must come from the user's installation and is not a release asset.
The generator, route export/manifest/overlay, and sidecars were removed because
current Animation no longer consumes them. Edit the scene JSON directly and run
the core suite; visual acceptance remains a separate game session.

`align_helmet_contact.py` produced the previous removal and equip
clip. It derives the ground-model-to-head transform from matching Constellation
shell vertices and the worn NIF's skin binding, then replaces only the packed
`R_AnimObject1` track. See [contact alignment](../docs/HELMET_CONTACT_ALIGNMENT.md)
for inputs, reproduction, and the remaining live acceptance gate.

`clip_native_animation.py` crops locally extracted native AF motion with sparse-key
boundary interpolation, original timing, source/output hashes, and a round-trip
motion comparison. It also runs the OSF native AF importer and can render a skeletal
preview. The MQ101 Lin/Heller equip candidates and their exact crop/handoff frames
are documented in `local/mq101-helmet-equip/README.md`. They are private authoring
inputs. The accepted Lin candidate now supplies the normal equip clip:

- `prepare_mq101_preview.py` fits the native carrier to Constellation and rebases
  it onto `R_AnimObject1`; the isolated console preview remains available.
- `integrate_lin_equip.py` adds the 12-frame pickup/held blend lead-in, checks the
  entire motion round trip and seated fit, and runs the native AF importer.
- Its verified `build/lin-equip/helmet_held_to_head.af` is copied to
  `dist/OSF/SuitProtocol/Animations/helmet_held_to_head.af`. The scene cues use
  hide F68, release/reveal/seal F71, and prop destruction F73.

The pre-integration equip AF and scene JSON are retained in
`build/lin-equip/before/`. Pickup, hold, stow, and native cleanup are unchanged.
These are locally derived game assets for this test deployment;
source extracts and preview payloads stay outside release packaging.

`prepare_lin_removal_preview.py` builds a separate removal candidate under
`local/lin-removal-preview/Data`, with evidence in `build/lin-removal-preview`.
It reverses fitted Lin frames 140-120, blends across the repeated chin adjustment
to frame 82 over eight frames, then reverses 82-0. Twelve leading frames allow
the native entry blend; eighteen trailing frames blend into the preserved pre-Lin
endpoint. The contact clip is 141 frames / 4.667 seconds; existing hold and stow
stages follow it. Hair/hood suppress at F62, the seated helmet handoff commits at
F63, and hair returns at F66 while the shell still overlaps the head.

The user accepted this preview in game. Its exact AF bytes now supply the normal
`helmet_head_to_held.af`, with the same F62/63/66 cues in both removal scenes.
The in-game preview command (`DebugPreviewLinRemoval`) has since been retired, so
the builder's private scene pack is no longer playable; its AF output is what a
regeneration reuses. The old clip and scene JSON are backed up under
`build/lin-removal/before`.
The builder reads its pinned endpoint from
`local/lin-removal-preview/original_removal_endpoint.af` so future regeneration
does not accidentally consume the promoted clip as its own source.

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
can apply. See [female validation](../docs/FEMALE_HELMET_VALIDATION.md).

Survey statistics are weighted by armor record. Shared models therefore repeat
in the headline numbers; use distinct model pairs when assessing geometric
coverage. An approximate fit reports an estimate, even when its residual is
small. Large residuals require inspecting the selected geometry before using
the transform.

The [2026-10-20 base-game findings](../docs/HELMET_FIT_SURVEY.md) record the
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
establish in-game latency or spatial balance. `build_removal_audio.py` remains the
earlier reversed-recording experiment, which was rejected during audition.

`build_handling_foley.py` accepts the same source/FFmpeg options and adds the
short pickup/stow tracks. Add `--stage`, then regenerate the scene document.
`build_sound_comparison.py --ffmpeg <ffmpeg.exe>` exports the six motions and
their synchronized sound as a self-contained Space preview under build output.
See [comparison and reproduction](../docs/HELMET_AUDIO_COMPARISON.md).

## Face-clearance experiment (2026-10-27)

`build_face_clearance_preview.py` creates review-only candidates for Lin equip,
Heller equip and shared removal. The first pass separates lift, forward offset
and pitch, with an 8-degree head tuck. Omitting `--path` reproduces that pass
under `build/helmet-face-clearance-20261027`.

**Second pass rejected by the user (2026-10-28).** Its large 80-degree tilt made
the head appear to enter through the visor instead of the neck opening. The
collision helper checks the opaque shell only; omitting the visor let an
invalid entry path appear numerically better. Reduced shell intersections and
valid arm reach did not establish plausible helmet donning. Do not promote or
use that pass as the starting point for further refinement.

The first pass is retained as experimental evidence, not an accepted clearance
fix. The second pass's rejected AFs, video and measurements remain under
`build/helmet-face-clearance-v2-20261027`, with the withdrawn authoring preset
saved there as `rejected-path.json`. Further work should keep the helmet's neck
opening as the entry route, include the visor as a barrier, and make modest
adjustments to the original lift/tilt and head tuck. Review the full helmet,
including visible glass and hands, before judging any diagnostic cutaway.

Only the six arm rotation tracks and `C_Head` rotation change. Both hands keep
their original grips. Other packed tracks, translations, scales, priorities,
durations, sounds and scene documents remain unchanged. Source AF hashes are
pinned. Generation writes only into ignored build output; it does not deploy.

```powershell
# Reproduce the first pass; this does not promote or deploy it.
python authoring/build_face_clearance_preview.py --mesh-converter <MeshConverter.py>
& <blender.exe> --factory-startup -b --python-exit-code 1 -P authoring/render_face_clearance_preview.py -- build/helmet-face-clearance-20261027
python authoring/encode_face_clearance_preview.py --ffmpeg <ffmpeg.exe>
```

The rejected second movie shows the first candidate above the rejected
candidate, front left and side cutaway right. It includes the entire modified
interval and skins a vanilla female base head against the **decoded AFs**.
Glass, hair and arms are omitted; the side cutaway removes the near half of the
shell only for display. Heller uses the same reference head, not his live face.

The rejected preview used `helmet_clearance_geometry.py` to check head triangles
above the lower jaw, including temples, ears, crown and rear scalp, against the
**uncut opaque** shell. That preview did not test the visor or establish a valid
entry route. The helper now supports separate shell, visor and combined queries.
BVH candidates are filtered with segment/triangle intersection tests. Red marks
additional intersecting triangles; amber marks triangles that also intersect
the helmet in its seated fit on the same posed head. The seated reference
already overlaps this base head, so amber is not a clearance pass. Triangle
area totals are a diagnostic proxy, not penetration depth or actual contact area.

The rejected pass reduced some sampled opaque-shell crossings but worsened the
actual motion. It also retained front, rear-temple and crown intersections.
Character morphs, hair, engine blending and live-game fit remain unverified.

The candidates pass native import, half-frame grip/encoding checks and seated
contact checks; these do not validate the entry route. The rejected sweep allowed
at most 3 mm deviation from its
analytical trajectory between 30 Hz keys; observed deviation is below 2.25 mm.
Observed grip deviation is below 1.54 mm / 0.26 degrees, and seated contact
error is below 0.22 mm / 0.010 degrees. Rendered geometry includes those encoded
deviations.

`report.json` records hashes, parameters and AF checks; `head-overlaps-all.json`
records every half-frame sample; `video-report.json` records movie hashes,
timings and full-file decode success. `--stills` renders a small inspection set;
`--analyze` measures intersections without rendering. The archived first movie
used a narrower face-only red overlay; regenerated comparisons use the full
head region and the two-colour legend above.

### Small-adjustment retry (2026-10-28)

**Rejected by the user as visually worse.** The normal installed animations
remain the baseline. The small-adjustment preset was withdrawn from `authoring/`
and archived as `build/helmet-face-clearance-v3-20261028/rejected-small-adjustments.json`.
Although average intersecting triangle area decreased, Lin's peak additional
temple triangle count increased from 911 to 974 on the reference head. These
metrics did not establish a consistent visual improvement.

The isolated game test started with private candidate overrides, but no fresh
cycle capture completed before rejection. The owned game was stopped normally,
the temporary setup cleaned up, and installed payload/source-save hashes checked.
The normal installed animations were never replaced. Preserve the failed preview
and test evidence; do not promote any of these candidates as a clearance fix.

The rejected preset starts from the first preview's curves, with
smooth corrections that return to zero before the unchanged seated handoffs:

- Lin: up to 2 cm more lift, 1 cm forward, and 2 degrees more head tuck
  (10 degrees total). Helmet tilt is unchanged from the first preview.
- Heller: up to 1 cm forward and 3 degrees less helmet tilt. Lift and head tuck
  remain as in the first preview. This avoids adding lift to the final approach.
- Shared removal reverses the Lin correction.

```powershell
# Reproduction of the rejected experiment only.
python authoring/build_face_clearance_preview.py --output build/helmet-face-clearance-v3-20261028 --adjustments build/helmet-face-clearance-v3-20261028/rejected-small-adjustments.json --compare-to build/helmet-face-clearance-20261027 --mesh-converter <MeshConverter.py>
& <blender.exe> --factory-startup -b --python-exit-code 1 -P authoring/render_helmet_full_preview.py -- build/helmet-face-clearance-v3-20261028
python authoring/encode_face_clearance_preview.py --output build/helmet-face-clearance-v3-20261028 --ffmpeg <ffmpeg.exe>
```

The quarter-speed comparison shows the first preview above the small-adjustment
candidate, front left and side right. Both rows show the **complete helmet**,
lightly tinted transparent visor and skinned glove/cuff meshes. Lower forearms
and torso are omitted to keep the grip visible. The hands use the original
decoded finger tracks and NIF skin bindings. Missing elbow/deltoid cloth helper
bones can follow explicit nearby arm bones in the preview; this is not a live
cloth simulation. The same unmorphed female reference head is used for both
motion families, so Heller's actual face still requires in-game review.

`full-helmet-overlaps-all.json` records opaque-shell and visor intersections
separately at half-frame intervals. The renderer fails its complete geometry
check if any candidate head/visor intersection is found. The first preview's
approach is retained with bounded local corrections, and the full visor remains
visible when judging the entry through the neck opening. This sampled check
does not prove continuous clearance; rim and temple clipping remains. Do not
interpret a lower aggregate intersection score as a fully clear fit or an
accepted motion. All candidates remain in build output and are not deployed.
