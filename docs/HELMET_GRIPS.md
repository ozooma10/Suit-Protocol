# Helmet grips and Helmet Studio

Suit Protocol plays one third-person removal clip. A helmet mod can supply one loose JSON file with the hand grip and the rigid alignment of its carried model. Automatic mode uses that alignment for the handoff, carry, and inherited hip placement. Players install the file with the helmet. The matching OSF Animation build must expose `OSF_RegisterClipPoseV1` for fitted hand motion.

## Fit a helmet in game

The **Suit Protocol – Shared Grips** overlay goes after Suit Protocol and OSF Animation in MO2. The optional **Helmet Studio – Grip Editor** overlay adds the room and requires OSF UI with its native menu API. Enable `SuitProtocolHelmetStudio.esm` for the studio.

1. Enable Helmet Studio and its ESM in the **Helmet Studio** MO2 profile. Launch through SFSE. Load the `SuitProtocolMagenta` test save, or enter the studio with `coc SPHelmetStudio`. Equip the helmet on a third-person player and make it visible.
2. Open **Helmet Studio · Grip editor** in the OSF Settings launcher. The console command `cgf "SPHelmetView.InStudio" 7` opens the same panel. It restores the studio camera when entering from normal gameplay. A free camera that is already active keeps its angle. To recall the saved face-on angle, enter `fov 50` and then `cgf "SPHelmetView.Start"`.
3. **Inspect frame 62** holds the last worn frame. Select **Left hand** or **Right hand** from the wearer's perspective. **Toward helmet** moves the selected hand inward in millimetres. The plus and minus buttons step by 0.5 mm or 1 degree. You can also type a value. Under **Finger adjustments**, change a single finger's base curl, middle bend or spread.
4. **Play removal** tests the ordinary manual removal and its handoff with the current edits. **Lift clearance** adds outward travel after frame 62, peaking between frames 67 and 78. Use **Re-equip**, then **Inspect frame 62** for another pass. For a new shell, **Starting grip** lets you choose a similar existing fit.
5. Under **Carried helmet**, enable **Include carried alignment in export**. The six controls start at the helmet's current model fit, or zero for a new model. With the helmet equipped and visible, choose **Inspect in hand**. The real removal pauses at frame 72, after the worn model has given way to the carried one. Adjust translation in millimetres and rotation in degrees. Use **Play removal** to continue or **Show on hip** to inspect the stow with the same correction. The hip setting must be enabled to see the stow. The studio free camera can be repositioned for a side view.
6. **Save helmet profile** displays the path to a ready-to-install file. The export root is normally `Documents/My Games/Starfield/SFSE/HelmetStudio/Exports/`. Copy its `SFSE` directory into your mod's Data root. You can rename the JSON to your mod name. Restart the game after installation. **Reload installed profile** rereads the installed profiles and discards the current draft.

The editor exports the actor's actual worn paths, including separate pieces on multipart helmets. If the other body variant uses different meshes, fit it on that body and save again. Studio writes both fitted variants into the same JSON, each with its own grip and alignment. An untested variant needs its own fitting pass. The 57 bundled hand presets were fitted on the male studio player and reference gloves. The Monster Costume preset has known clipping. Integrated suits and NPC-only items can be inspected on the supplied studio mounts.

Including carried alignment makes an otherwise eligible standalone helmet available to Automatic mode. A deliberately confirmed zero alignment is valid. Leaving the checkbox off exports a hand-only file and preserves the usual model-fit eligibility rules. Integrated suits, storage-case ground models, explicit unsupported profiles and disabled model pairs remain excluded. Existing per-form custom hip placements take precedence at the hip. The [offline fitter](MODDED_HELMETS.md) remains available for measuring model pairs from meshes.

## Ship a profile

Example file in `Data/SFSE/Plugins/SuitProtocol/HelmetGrips/SurveyHelmet.json`:

```json
{
  "schema": 1,
  "wornMeshes": ["clothes/my_mod/survey_helmet_m.nif"],
  "ground": "clothes/my_mod/survey_helmet_go.nif",
  "carriedAlignment": {
    "positionMm": [0, 4.5, -2],
    "rotationDegrees": [0, 2, 0]
  },
  "baseGrip": "constellation-v1",
  "leftHand": {"inwardMm": 3},
  "rightHand": {"inwardMm": 2, "thumbCurlDegrees": 4, "liftClearanceMm": 1}
}
```

- `wornMeshes` contains the paths that must be present together on the equipped helmet. Paths are relative to Meshes, case-insensitive, and accept either slash. A matching mesh can be reused by any number of armor records across load orders. A mesh replacement at the same path can supply an overriding profile. An optional `ground` path narrows the match to a particular carried model.
- `baseGrip` selects a fitted preset. It defaults to `constellation-v1`. The editor lists the available names and writes their stable IDs. The optional hand fields are adjustments to that preset. Omitted values are zero.
- `carriedAlignment` stores an absolute correction in the Constellation carrier's local axes. `positionMm` takes X, Y, Z (±2000 mm), and `rotationDegrees` takes X, Y, Z (±180°), composed as Rz × Ry × Rx. Both triples are required. The game matches the exact ground path and complete set of equipped worn paths. Later filenames win between equivalent combined fits. Existing schema-1 hand-only files and separate `HelmetFits` corrections remain supported.
- When two body meshes have different fits, Studio adds the second complete schema-1 profile under the optional `variants` array. Edit and save each variant on its own body. Both use the same export filename.
- Each hand accepts `alongMm`, `acrossMm`, `inwardMm` and `rollDegrees`, `tiltDegrees`, `twistDegrees`. The three axes are along the palm toward the fingers, across the palm, and inward toward the shell. The three rotational components form a rotation vector in that same basis. Wrist translations accept −100 through 100 mm and rotation components accept −90 through 90 degrees. Positive `liftClearanceMm` moves outward during the lift and accepts 0 through 100 mm.
- Finger fields combine `thumb`, `index`, `middle`, `ring` or `pinky` with `CurlDegrees`, `BendDegrees` or `SpreadDegrees`. For example, `rightHand.thumbCurlDegrees` affects the wearer's right thumb.
- Author files take priority over bundled matches. Within each group the most specific matching mesh set wins, with a matching ground path breaking a tie. Equal-specificity author files use the last filename in sorted order. A malformed file is skipped with a message in `Suit Protocol.log`. If a distinct female worn mesh has no dedicated profile, the runtime falls back to the armor's male worn-mesh preset while keeping female body clearance. An otherwise unmatched standalone helmet automatically estimates a parametric grip on top of `constellation-v1` from its ground NIF's LOD0 `.mesh` side/crown profile (falling back to its `BSGeometry` bounding boxes when `.mesh` vertices are unavailable), cached per model pair and alignment. Unfitted ground models whose centroid differs noticeably from Constellation's reference origin also receive a translation-only auto-centering fallback, and inherited hip placements nudge shells wider or deeper than Constellation slightly rear-right to clear the resting glove and thigh.

## Playback and verification

The [vanilla carry review](VANILLA_HELMET_FITS.md) lists the additional helmets checked on both player bodies. For these presets the runtime solves the grounded surface-contact grasp at frame 62 (applying only the static female rig/glove delta on female bodies) and holds both wrists and all 20 finger joints rigidly locked in carried-helmet space through frame 79 before blending smoothly back to the base clip by frame 87. Helmet Studio applies author hand, finger, and `liftClearanceMm` adjustments on top of that grasp.

`authoring/build_grip_library.py --rig PATH_TO_HUMAN_SKELETON_RIG` builds the shared reference poses and the fitted control keys in `dist/SFSE/Plugins/SuitProtocol/grip-library.json`. Both runtime and editor select from this library. Only the arm, finger, and helmet carrier channels are prepared for frames 49–87. The right-hand carrier compensates both rotation and translation to preserve the authored helmet path. The rest of the motion comes from `helmet_head_to_held.af`.

The shared removal includes an earlier two-handed touch on the faceplate around frame 40. Mantis and 31 other playable helmet loadouts have fitted arm rotations for the approach and release before frame 49. These fits were inspected on both player bodies with Mantis gloves. Helmets with a satisfactory stock touch use the original motion during that gesture. Each `visorReach` key in a fitted authoring recipe gives the wrist translation in millimetres followed by its rotation vector in degrees, both in head-bone axes. Custom helmets inherit this reach from their chosen `baseGrip`. The Studio hand controls adjust the later crown grip and lift.

Build `suit-protocol-grip-check` with xmake and run it with the grip library path to check all presets, runtime bounds sizing, and author adjustment serialization. The full historical AF bakes remain reproducible from the authoring recipes for comparison.

### Putting the helmet on

The [equip comparison gallery](helmet-equip-comparisons.html) shows the before and after on both bodies with Mantis gloves. Select a helmet and gesture to see the same frame from the same camera.

Lin and Heller each use one shared equip clip and drive all 27 output channels (both arms, all 20 finger joints, and `R_AnimObject1`). At scene start the equipped helmet selects its grip preset (or automatic parametric fit) for either the hip pickup or the direct return from a waist hold. Lin locks both wrists to the grounded crown grasp in helmet space during the lift and seat (`F40–F74`, seating at frame 71), while Heller preserves its lower-rim hold and applies the helmet's lateral width delta (`F32–F74`, seating at frame 73); both smoothly blend in the fitted finger curls and compensate the right-wrist attachment's rotation and translation so the helmet follows its authored path.

`authoring/helmet-grips/equip-contact.json` supplies the reviewed post-seat finishing-gesture wrist offsets (and pre-lift adjustments) in head-bone axes. The library builder samples each source clip once, and the runtime solves and caches both equip clips for every preset.

An author profile inherits finishing-gesture offsets from its `baseGrip`, while Helmet Studio's individual hand and finger controls apply to removal, Lin equip, and Heller equip. The exported carried alignment applies whenever the helmet is attached.

## First-person equip and removal

The player's first-person arms use the same worn-mesh match, female fallback, automatic ground-model sizing, body variant, and installed hand edits. During the two-handed carry of either direction, the solver locks both wrists to the grounded frame-62 grasp in carried-helmet space and blends in its finger rotations: equip holds the lock from the first visible frame through seating (`route 42–95`, releasing over `98–106`), while removal reaches full lock at handoff (`route 63`), releases the left hand as it drops (`104–119`), and holds the right hand through lowering (`120–135`). It also transfers the fitted visor reach on removal and Lin's post-seat wrist adjustments on equip. The right-wrist attachment compensates for the solved arm motion to preserve the helmet path.

The gloves and the equipped ground model are drawn together by OSF Animation's native first-person scene runtime (`suitprotocol.helmet_1p_equip` / `suitprotocol.helmet_1p_remove` with `skeleton: "firstPerson"`, `mask: "arms"`). A separate carried-model fit supplies the shell alignment, and `OSF_RegisterClipPoseV1` applies each helmet's wrist, finger, and `R_AnimObject1` grip adjustments live in memory over the static `helmet_1p_equip.af` and `helmet_1p_remove.af` clips. An unmatched standalone helmet uses its automatically sized parametric grip (or `constellation-v1` if its ground geometry cannot be read). Glove thickness and existing fit errors carry over, with no placeholder slot files, no runtime disk writes, and no per-session helmet cap.

Run `xmake run suit-protocol-grip-check dist/SFSE/Plugins/SuitProtocol/grip-library.json --first-person` to check both directions for every preset on both body variants, visor reach, and a custom thumb edit.
