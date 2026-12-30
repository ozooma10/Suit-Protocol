# Authoring

Scripts that generate the shipped animations, sounds and data. Run them from the repository root. Most write
to `build/` and copy into `dist/` only with `--stage` or `--promote`.

They need `pip install -r authoring/requirements.txt`. The motion builders also need the sibling `glb2af`
checkout (or `SUIT_GLB2AF`) and private game extracts in `authoring/local/`, which must never be committed.

## Hip fits

Build `xmake build -y suit-protocol-hip-survey` and run `python authoring/survey_hip_fits.py "<Starfield>/Data"`.
This checks the shipped `HipFits.json` against automatic placement. Use `--fits path/to/HipFits.json` to try a candidate.
The survey uses a fixed right-side view and accepts only right-side clips with no angle or tilt. Check other placements in the Helmet Fit Editor.

`build/hip-survey/survey.csv` covers both adult body meshes and standalone helmets in `Starfield.esm`.
It measures projected area hidden by the suit in mm² for Belt clip, Tucked and the moving tether. Front and back
are counts of covered clamp samples out of 475. A correction must keep at least 90% of the back seated
without increasing coverage of the face, helmet or tether. This is a neutral pose viewed from the clip side.
Check motion and body morphs in game.

## What makes what

Clips are in `dist/OSF/SuitProtocol/Animations`, sounds in `dist/Sound/OSF/SuitProtocol`.

| Output | Script |
| --- | --- |
| `helmet_head_to_held.af`, `helmet_held_to_head.af` | `refine_helmet_clearance.py`, then `reroot_cutscene_clips.py` |
| `helmet_held_to_head_heller.af` | `build_motion_variations.py`, then `reroot_cutscene_clips.py` |
| `helmet_held_to_stow.af`, `helmet_stow_to_held.af` | `fit_helmet_tether.py` |
| `helmet_held_to_stow_tucked.af`, `helmet_stow_to_held_tucked.af` | `fit_helmet_hip.py`, copied and renamed by hand |
| `helmet_stowed_to_head*.af` | `build_continuous_equip.py` |
| `helmet_1p_*.af` | `test/game/first-person/build_fixture.py` |
| `suitprotocol.osf.json` variants | `build_variation_scenes.py` |
| `authoring/grip-library.json` | `build_grip_library.py` |
| `dist/.../grip-library.bin` | `xmake run suit-protocol-grip-check --compile authoring/grip-library.json dist/SFSE/Plugins/SuitProtocol/grip-library.bin` |
| `HelmetModelFits.generated.h` | `build_helmet_model_fits.py` |
| `helmet_unequip_foley.wav` | `build_removal_foley.py` |
| `helmet_stow_foley.wav`, `helmet_unstow_foley.wav` | `layer_carabiner_foley.py` |
| `helmet_*_foley_tucked.wav` | `build_handling_foley.py`, copied and renamed by hand |
| `helmet_unequip_foley_1p.wav` | `build_first_person_foley.py` |
| `helmet_carabiner.nif` | `build_belt_tether_nif.py`, run in Blender |

- `fit_helmet_hip.py` and `build_handling_foley.py` still use the untucked filenames. Don't use `--stage` with
  `build_handling_foley.py`: it overwrites the belt clip sounds.
- Rebuild `authoring/grip-library.json` and recompile `dist/SFSE/Plugins/SuitProtocol/grip-library.bin` after changing a clip.

## Scene cues

Edit the base scenes in `suitprotocol.osf.json`, then run `build_variation_scenes.py`. Clips are 30 fps.

| Clip | Key frames |
| --- | --- |
| Removal | 63: helmet moves from head to hand |
| Held to head, Lin | 71: seated, 73: hand copy removed |
| Held to head, Heller | 73: seated, 75: hand copy removed |
| Hip to head, Lin / Heller | 11: grabbed, 21: unclipped, 88 / 82: seated |
| Hip to head, tucked, Lin / Heller | 15: grabbed, 83 / 77: seated |
| Stow | 16: hip takes over, 17: hand copy removed |
| First-person equip | 53: seated |
| First-person removal | 21: in hand, 114: on hip |

- `transition.commit` marks the switch. An interruption before it goes back, after it finishes.
- Every frame that attaches the helmet also needs a `helmet.apply_appearance` cue.
- Author base attachments on `R_AnimObject1` with no offset. The generator adds `.left` nodes with the same timings, `L_AnimObject1` and a left-arm carry mask. The clip callback mirrors the fitted third-person pose before OSF applies the mask. First-person and Tucked routes keep their original hand.
