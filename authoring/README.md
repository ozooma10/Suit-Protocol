# Suit Protocol helmet authoring

The normal transition workflow uses OSF Studio and the existing `.af` files. It does
not require Blender or any `.blend` file. The Blender scripts documented below are
legacy, optional tools for regenerating local preview assets; they are not part of the
animation-editing workflow and their generated assets must never be redistributed.

## Route compiler pipeline

The checked-in route inputs are `helmet-route.export.json` (portable Studio route,
stations, bindings, and clip metadata) and `helmet-route.manifest.json` (Suit
Protocol's five scene IDs, cue bindings, and acknowledged adapter overrides). From
the repository root, regenerate the runtime contract and verification sidecars with:

```powershell
.\authoring\regenerate.ps1
```

CI and packaging use the non-writing parity check:

```powershell
.\authoring\regenerate.ps1 -Check
```

Pass `-StudioDir <path>` when Studio is not in the usual sibling workspace. The
generator writes `dist/OSF/SuitProtocol/suitprotocol.routes.osf.json` plus
`authoring/generated/scene-ids.json` and `profiles-default.json`. Do not hand-edit
those outputs.

All numeric scene marks use the one canonical calculation:

```text
durationFrames = round(durationSeconds * fps)
at = round4(frame / durationFrames)
```

Destroy marks use the transition event plus `holdFrames`, clamp below `1.0`, and
must preserve at least 100 ms of renderer overlap. The composed pickup at frame 10
and stow handoff at frame 89 are intentionally documented in the manifest rather
than hidden in generated JSON.

`profiles-default.json` verifies only the route-derived handoff attachment and
hold/settle timing. Regeneration never rewrites the live-tuned
`dist/SFSE/Plugins/SuitProtocol/profiles.json`, its `stowAttachment`, comments, or
per-form profiles.

## Legacy Blender build (optional)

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
- Author integer event frames in Studio. The route compiler derives every runtime
  fraction using the formula above; never maintain `frame / 99` values by hand in a
  scene document. The current composed clips retain their documented frame-10
  pickup, frame-24 unseal event, frame-75 seal event, and frame-89 stow handoff.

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
  Animate → Sockets & props → "Load prop GLB…". Studio sockets use the same
  fields as the attachment guides here (bone-local translation, XYZ degrees,
  uniform scale) and support `$ActorRoot` for actor-root-relative stow. Copy
  hand values into the OSF prop action and stow values into
  `stowAttachment`; Studio's "Copy JSON" button supplies the socket transform.

### Editing the shared transitions in OSF Studio

Use one unisex set. The shared Hold pose is the female native Unity Astronaut
pose selected for both body types. The helmet GLB is optional and Blender is not
part of this workflow.

#### Unequip → Hold

1. In OSF Studio, open **Animate** and click **Import…**.
2. Choose `dist/OSF/SuitProtocol/Animations/helmet_unequip.af`.
3. In Simple mode, open **Helmet animation** and click **Blend end into Hold**.
4. Studio keeps the imported animation as the Base layer. It creates identity
   adjustment keys 18 frames before the end and shared-Hold keys on the final
   frame, so only that edge changes.
5. Scrub the final 18 frames, select the body/hand bones that need work, and
   adjust those keys. Keep `R_AnimObject1` as the helmet carrier.
6. Export the result as `helmet_unequip.af`.

#### Hold → Equip (or another destination)

1. Import `dist/OSF/SuitProtocol/Animations/helmet_equip.af`.
2. Click **Blend start from Hold**.
3. Studio keys the shared Hold pose on frame 0 and returns to the untouched base
   clip by frame 18. Polish that short opening blend, then export
   `helmet_equip.af`.

If the second clip should end at the hip stow instead of re-equipping, import
that destination clip and use the same **Blend start from Hold** action. The
button describes the edge being fixed; it does not assume what the rest of the
base animation does.

#### Optional helmet preview and Suit handoff

Load `constellation_helmet_prop_preview.glb` only when you want to see the
helmet or author the final OSF-prop → `C_Hips` handoff. Studio then exposes
**Match handoff** and **Copy Suit handoff**. The match frame is calculated from
the imported clip's duration, and the solver keys `R_AnimObject1` so its
world-space prop transform agrees with the Suit Protocol socket before the
runtime ownership swap.

The preview GLB calibration is display-only. Never bake it into the carrier or
copy it into Suit Protocol; runtime models use their own native pivots.
