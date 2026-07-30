# Suit Protocol Blender authoring

This directory contains the reproducible setup for a local Blender 5.1 helmet-animation
scene. The generated scene embeds vanilla Starfield meshes and is therefore written to
the gitignored `authoring/local/` directory. Never redistribute that `.blend` or the
contents of `authoring/local-assets/`.

## Build

The following local inputs are expected:

- `authoring/local-assets/nif/` — the Constellation male suit NIFs and
  `spacesuit_constellation_helmet_go.nif`.
- `authoring/local-assets/geometries/` — only the external `.mesh` files referenced by
  those NIFs, extracted from the user's own Starfield BA2 archives.
- `C:\Modding\Starfield\OSF Animation Tools\_phaseA_work\helmet_unequip_edited.blend`
  — the verified Starfield/Auto-Rig Pro control-rig scene.

Run:

```powershell
& 'C:\Program Files\Blender Foundation\Blender 5.1\blender.exe' `
  -b 'C:\Modding\Starfield\OSF Animation Tools\_phaseA_work\helmet_unequip_edited.blend' `
  -P 'C:\Modding\Starfield\Suit Protocol\authoring\build_blender_scene.py'
```

The result is `authoring/local/SuitProtocol_HelmetAuthoring.blend`.
The build retimes the upper-body action in memory: frame 24 is held through
frame 36, then the remaining motion is resampled to finish at frame 98. Because
the source proxy is offset from the worn helmet at frame 24, the retimer also
moves the `R_AnimObject1` carrier onto the worn helmet for the visual swap and
eases that correction out through frame 48. The overlap therefore presents one
helmet shell instead of two separated helmets.

To export the shipped light-preserving clip directly from the verified source:

```powershell
& 'C:\Program Files\Blender Foundation\Blender 5.1\blender.exe' `
  -b 'C:\Modding\Starfield\OSF Animation Tools\_phaseA_work\helmet_unequip_edited.blend' `
  -P 'C:\Modding\Starfield\Suit Protocol\authoring\retime_helmet_handoff.py' `
  -- 'C:\Modding\Starfield\Suit Protocol\dist\OSF\SuitProtocol\Animations\helmet_unequip.af'
```

The retimer modifies only the in-memory action; it does not save or overwrite
the external source `.blend`.

## Scene conventions

- 30 fps, frames 0 through 98 (3.3 seconds).
- Animate the Auto-Rig Pro object named `rig`; export the evaluated Starfield deform
  armature named `armature_obj`.
- The Constellation suit is a visual clearance reference driven from the deform rig.
  Extra cloth/backpack bones that are not part of the 97-bone animation rig remain at
  their imported rest pose.
- The orange `SP_Hand_Attachment_EDIT_ME` and `SP_Stow_Attachment_EDIT_ME` empties use
  the same local translation, XYZ rotation, and uniform scale fields as their
  runtime owners: the hand transform is copied to OSF's scene action, while the
  stow transform is copied to Suit Protocol's helmet profile.
- The stow guide uses a captured live-game `C_Hips` reference pose. The runtime
  attaches to the actual `C_Hips` node so the helmet follows pelvis and body motion.
- Unequip cues are at frame 24 (OSF hand prop), frame 36 (hide the worn helmet
  and commit after the held, near-face light-preserving overlap), and frame 89
  (OSF prop destruction plus persistent-stow creation). Equip cues are also
  marked at frames 10 and 75.

Open the embedded `SP_README_FIRST` text inside Blender for the short interactive
workflow and export instructions.

## OSF Studio preview mesh

`export_suit_preview_glb.py` exports the Constellation suit as a rig-driven preview GLB
for OSF Studio's Animate surface (bones renamed to native Starfield names; cloth and
backpack helper bones stay at rest):

```powershell
& 'C:\Program Files\Blender Foundation\Blender 5.1\blender.exe' `
  -b 'C:\Modding\Starfield\Suit Protocol\authoring\local\SuitProtocol_HelmetAuthoring.blend' `
  -P 'C:\Modding\Starfield\Suit Protocol\authoring\export_suit_preview_glb.py'
```

The script writes two GLBs to `authoring/local/` (both embed vanilla meshes: keep them
local, never redistribute):

- `constellation_suit_preview.glb` — the suit without the worn helmet, for Animate →
  Preview mesh → "Load body / suit GLB…".
- `constellation_helmet_prop_preview.glb` — the helmet GO as an identity-rooted prop for
  Animate → Sockets & props → "Load prop GLB…". Studio sockets use the same profile
  fields as the attachment guides here (bone-local translation, XYZ degrees, uniform
  scale) and support `$ActorRoot` for actor-root-relative stow, so hand/stow values copy
  verbatim between the profile, this scene, and Studio. A socket's "Copy JSON" button
  emits a ready-to-paste `handAttachment`/`stowAttachment` block.

Set `INCLUDE_WORN_HELMET = True` in the script for a suit that always wears the helmet.
