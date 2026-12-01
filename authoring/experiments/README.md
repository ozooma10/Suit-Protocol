# Authoring experiments and retired workflows

Nothing in this folder regenerates a shipped file. These scripts are review-only
previews, rejected experiments and the retired Blender/Studio workflow, kept as
evidence and for reproduction. For the regeneration path see
[../README.md](../README.md).

The command-line scripts import the shared modules in `authoring/` (`af_motion`,
`asset_io`, `rigid_math`, `refine_helmet_clearance`, ...) through a small
`sys.path` bootstrap; run them from the repository root as
`python authoring/experiments/<script>.py`. The Blender scripts add this folder
to `sys.path` for their sibling imports (`retime_helmet_handoff`,
`build_blender_scene`, `helmet_clearance_geometry`). Repository-root, `build/`
and `authoring/local/` paths resolve exactly as they did before the move.

## Retired Blender workflow

The Python helpers are retained as historical Blender tools, not build or
packaging steps. They may need path updates before reuse:

- `build_blender_scene.py`: assembles the Constellation suit/helmet reference from locally extracted NIF/mesh assets and the earlier control rig.
- `retime_helmet_handoff.py`: retimes the earlier head handoff action in memory.
- `export_suit_preview_glb.py`: exports preview meshes for the retired Studio workflow; source material, not a supported live-game integration.

`build_blender_scene.py` also copies the external `human_skeleton.rig` into
`authoring/local/`, which is the default `--rig` of `../fit_helmet_hip.py`.

## Audio experiments

`build_removal_audio.py` remains the earlier reversed-recording experiment,
which was rejected during audition. The shipped removal foley comes from
`../build_removal_foley.py`.

`build_sound_comparison.py --ffmpeg <ffmpeg.exe>` exports the six motions and
their synchronized sound as a self-contained Space preview under build output,
using the `sound_comparison.html` template beside it.
See [comparison and reproduction](../../docs/archive/HELMET_AUDIO_COMPARISON.md).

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
python authoring/experiments/build_face_clearance_preview.py --mesh-converter <MeshConverter.py>
& <blender.exe> --factory-startup -b --python-exit-code 1 -P authoring/experiments/render_face_clearance_preview.py -- build/helmet-face-clearance-20261027
python authoring/experiments/encode_face_clearance_preview.py --ffmpeg <ffmpeg.exe>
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
python authoring/experiments/build_face_clearance_preview.py --output build/helmet-face-clearance-v3-20261028 --adjustments build/helmet-face-clearance-v3-20261028/rejected-small-adjustments.json --compare-to build/helmet-face-clearance-20261027 --mesh-converter <MeshConverter.py>
& <blender.exe> --factory-startup -b --python-exit-code 1 -P authoring/experiments/render_helmet_full_preview.py -- build/helmet-face-clearance-v3-20261028
python authoring/experiments/encode_face_clearance_preview.py --output build/helmet-face-clearance-v3-20261028 --ffmpeg <ffmpeg.exe>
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
