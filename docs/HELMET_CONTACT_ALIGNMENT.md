# Constellation head-contact alignment

2026-10-15. The user supplied consecutive frames showing the hand proxy appearing
inside the worn helmet's former position during unseal.

The F25 attach/hide actions execute together successfully in the game log. The
proxy is a ground-model Clone3D attached with an identity transform to
`R_AnimObject1`. The previous carrier correction targeted `C_Neck`; the visible
shell primarily follows `C_Head`, and the ground mesh has a different origin and
orientation from the worn mesh. At F25 the missing carrier-local correction was
approximately (-0.00153, -0.01699, +0.03709) metres and 11.32 degrees. This is a
model-space calculation, not a measurement inferred from screenshot pixels.

`authoring/align_helmet_contact.py` fits the corresponding ground/worn shell
vertices weighted entirely to `C_Head`, then composes that rigid fit with the
worn NIF's head skin matrix. The 32,465 fitted vertices agree within 0.041 mm.
The installed MeshesPatch helmet NIF has the same parsed geometry and skin data
as the local authoring reference. The flexible neck/collar geometry is not part
of the rigid fit.

Only the two head-contact AFs change. Full alignment covers F25-27 when removing
the helmet and F56-58 when replacing it. On each side, the carrier-local
correction eases in/out over 12 frames using smoothstep and quaternion blending.
Outside contact, the boundary correction follows the hand rather than holding
the proxy at the head. Arms, head motion, duration, marks, masks, hand/hip clips,
and profiles are unchanged. Other bones retain their original packed AF data.

## Reproduction

The helper requires Python with numpy, the existing glb2af tools/CALUMI DLL,
MeshConverter.py from the installed Starfield Blender extension, the human rig,
and privately extracted NIF/mesh files under `authoring/local-assets`. It rejects
inputs other than the original two clips by SHA-256 to prevent double application.
Original AFs are retained locally in `build/helmet-contact/original` and remain
available in Git history under the hashes recorded in the helper.

```powershell
python authoring/align_helmet_contact.py `
  --tools 'C:/Modding/Starfield/Tools/glb2af/tools' `
  --calumi 'C:/Modding/Starfield/Tools/glb2af/build/windows/x64/release/CALUMI.Animation.dll' `
  --mesh-converter 'C:/Users/skunko/AppData/Roaming/Blender Foundation/Blender/5.1/scripts/addons/starfield_blender_extension/MeshConverter.py' `
  --rig authoring/local/human_skeleton.rig `
  --input build/helmet-contact/original `
  --output build/helmet-contact
```

The helper writes the corrected AFs, decoded diagnostics, and
`alignment-report.json` to the output directory. It checks the encoded contact
against the intended pose and verifies that unrelated packed tracks are unchanged.

## Verification and acceptance

After AF quantization, maximum contact error is 0.202 mm / 0.026 degrees. Outside
the correction windows, carrier translation is unchanged and the largest
re-encoding rotation difference is 0.011 degrees. Both files load through OSF
Animation's native AF importer as 97 tracks and 2.467-second clips.
The existing Suit Protocol core test target also builds and passes.

Corrected SHA-256 values:

- `helmet_head_to_held.af`: `83715F09521038625E61B1FC055173D5A5B6D7EF5925F162C177B19D8E942116`
- `helmet_held_to_head.af`: `F3DF17CF5CC3F2E3DE93F45F2F682293F644A4F77494C4FC3ABADC21960BA5EC`

Both files were deployed to `MO2/mods/Suit Protocol/OSF/SuitProtocol/Animations`
with Starfield closed; destination SHA-256 values match the above. Installed
originals are backed up in `build/helmet-contact/deployed-original`. No DLL,
settings, profile, scene timing, or other deployed asset changed in this fix.

Fresh in-game acceptance is still required for the exact visible swap, fingers
against the corrected shell, flexible collar, off-axis looking, and both player
body rigs. This fit targets the vanilla Constellation helmet; it does not establish
placement for every other helmet or modded model.
