# Authoring

Scripts that generate the shipped animations, sounds and data. Run them from the repository root. Most write
to `build/` and copy into `dist/` only with `--stage` or `--promote`.

They need `pip install -r authoring/requirements.txt`. The motion builders also need the sibling `glb2af`
checkout (or `SUIT_GLB2AF`) and private game extracts in `authoring/local/`, which must never be committed.

## Fix Broken Meshes

This standalone Python 3.10+ tool builds a local mod for older Starfield NIFs that reference
renamed vanilla geometry. It needs no Python packages, SFSE, ESM or Suit Protocol installation.

1. Download [JMPZ11's lookup table](https://raw.githubusercontent.com/JMPZ11/nifskope-sf-mesh/e2b932ceb3d61d2bcb5ca2ef43dadcc5538de140/sf_mesh_map_1_11_33.v2.txt)
   from the [Starfield NIF Mesh Path Migration Tool](https://www.nexusmods.com/starfield/mods/9234).
2. Run the following from the folder containing the script. Substitute the game Data folder
   and one or more extracted mod roots. Include other mods that provide those meshes.
   Omit `--output` for an audit. Use a new filename for each build.

```powershell
python fix_broken_meshes.py --data "D:\Starfield\Data" --map sf_mesh_map_1_11_33.v2.txt --output "Local Mesh Recovery.zip" "D:\MO2\mods\Mark M"
```

3. Install the generated ZIP in MO2 with lower file priority than your existing mods.
   Disable it to undo the repair. The ZIP contains copies of your game files for local use.
   Distribute only this script and instructions. Download the lookup table separately.

The scan checks loose files under `meshes/` and NIFs in top-level general BA2 archives
of the supplied mods. It checks every selected mod, including losing overrides. It does
not read MO2 profiles or determine load order. Existing old paths in the selected roots
and game Data are preserved. The tool only restores hashed external mesh references when
the base game's version 2 mesh matches the destination SHA-1 and all referenced vertex
and index counts. Custom filenames, embedded geometry and material issues are outside
its scope. An old reference to a vanilla detail level will restore that vanilla shape.

Exit code 0 means the scan completed with no unresolved hashed paths. Code 2 means some
were skipped. Verified matches still go into the ZIP. There is no ZIP when nothing matches.
Code 1 means the scan failed. Compressed general archives must use zlib.

## Mark M 1.3 helmet

`python authoring/fix_mark_m_helmet.py "<MO2>/mods/Mark M" build/MarkM-Helmet-Fix.zip`

Install the ZIP with higher priority than Mark M. It removes three missing lower-detail mesh
references from the worn helmet so the shell and visor use their full-detail meshes. The ZIP
is for local use and stays out of the Suit Protocol release. To test the restored vanilla
detail levels, use Fix Broken Meshes with the original helmet NIF winning file conflicts.

## Hip fits

Build `xmake build -y suit-protocol-hip-survey` and run `python authoring/survey_hip_fits.py "<Starfield>/Data"`.
This checks the shipped `HipFits.json` against automatic placement. Use `--fits path/to/HipFits.json` to try a candidate.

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
| `grip-library.json` | `build_grip_library.py` |
| `HelmetModelFits.generated.h` | `build_helmet_model_fits.py` |
| `helmet_unequip_foley.wav` | `build_removal_foley.py` |
| `helmet_stow_foley.wav`, `helmet_unstow_foley.wav` | `layer_carabiner_foley.py` |
| `helmet_*_foley_tucked.wav` | `build_handling_foley.py`, copied and renamed by hand |
| `helmet_unequip_foley_1p.wav` | `build_first_person_foley.py` |
| `helmet_carabiner.nif` | `build_belt_tether_nif.py`, run in Blender |

- `fit_helmet_hip.py` and `build_handling_foley.py` still use the untucked filenames. Don't use `--stage` with
  `build_handling_foley.py`: it overwrites the belt clip sounds.
- Rebuild `grip-library.json` after changing a clip.
- `history/` and `experiments/` don't make anything that ships. The face-clearance experiments there were
  rejected in game.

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
- Keep attachments on `R_AnimObject1` with no offset. The fit is applied at runtime.
