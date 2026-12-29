# Fitting a helmet

For standalone helmets with a rigid ground model, Suit Protocol centers the model and sizes the grip from its mesh.
Make a profile if the result looks off. It is one JSON file you ship with your helmet mod.

For workbench skins, include the ground model's geometry names in your AVM texture entries alongside the worn names.
For example, the Pirate Corsair shell uses `PirateSet_Officer_Helmet_M:1` when worn and `OfficerHelmet_GO:1` when carried.
A grip file only changes placement.

## With Helmet Studio

Helmet Studio is an in-game editor. It needs OSF UI, the Helmet Studio overlay and
`SuitProtocolHelmetStudio.esm`.

1. Enter the studio with `coc SPHelmetStudio` and equip the helmet in third person.
2. Open **Helmet Studio · Grip editor** from the OSF Settings launcher, or run
   `cgf "SPHelmetView.InStudio" 7`.
3. Choose **Inspect frame 62** and move each hand until it sits on the shell. **Starting grip** lets you
   begin from a similar helmet.
4. If the carried helmet is out of place, tick **Include carried alignment in export** and adjust it with
   **Inspect in hand** and **Show on hip**.
5. Check it with **Play removal**, then **Save helmet profile**.
6. Copy the exported `SFSE` folder into your mod and restart the game. The panel shows the export path.

If the female model is different, repeat on a female character and save again. Both fits go in the same file.

## By hand

Put the file in `Data/SFSE/Plugins/SuitProtocol/HelmetGrips/`:

```json
{
  "schema": 1,
  "wornMeshes": ["clothes/my_mod/helmet_m.nif"],
  "ground": "clothes/my_mod/helmet_go.nif",
  "baseGrip": "constellation-v1",
  "carriedAlignment": { "positionMm": [0, 4.5, -2], "rotationDegrees": [0, 2, 0] },
  "leftHand": { "inwardMm": 3 },
  "rightHand": { "inwardMm": 2, "thumbCurlDegrees": 4 }
}
```

| Field | Meaning |
| --- | --- |
| `wornMeshes` | Every mesh the equipped helmet uses, relative to `Meshes` |
| `ground` | The dropped-item mesh. Needed for `carriedAlignment` |
| `baseGrip` | Preset to start from. Default `constellation-v1` |
| `carriedAlignment` | Moves the helmet in the hand and on the hip |
| `leftHand`, `rightHand` | Changes to the preset, from the wearer's side |

Each hand accepts:

- `alongMm`, `acrossMm`, `inwardMm`: up to ±150
- `rollDegrees`, `tiltDegrees`, `twistDegrees`: up to ±90
- `thumb`, `index`, `middle`, `ring` or `pinky` followed by `CurlDegrees`, `BendDegrees` or `SpreadDegrees`:
  up to ±90
- `liftClearanceMm`: 0 to 100, extra room while lifting

Your files win over the built-in presets. If two match equally, the last filename wins. Bad files are skipped
and named in `Suit Protocol.log`.

Suits with a built-in helmet can't be fitted.

## Measuring a whole load order

`authoring/fit_installed_helmets.py` measures the carried alignment of every installed helmet and writes a
small mod. It doesn't change grips. Run it again when your helmet mods change.

```powershell
python -m pip install -r authoring/requirements.txt
python authoring/fit_installed_helmets.py --data 'C:/Games/Starfield/Data' --mo2-profile 'C:/MO2/profiles/My Profile' --mesh-converter 'C:/Tools/MeshConverter.py'
```

Install `build/installed-helmet-fits/mod` as a mod. `report.json` beside it explains every helmet it skipped.
Without MO2, use `--plugins path/to/plugins.txt`.
