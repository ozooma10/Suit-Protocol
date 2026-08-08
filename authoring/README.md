# Suit Protocol helmet authoring

The normal transition workflow uses OSF Studio and the existing `.af` files. It does
not require Blender or any `.blend` file. The Blender scripts documented below are
legacy, optional tools for regenerating local preview assets; they are not part of the
animation-editing workflow and their generated assets must never be redistributed.

## Direct route pipeline

Studio now edits runtime overlay documents directly. The checked-in route source is
`helmet-route.overlay.osf.json`; `helmet-route.export.json` retains the portable
station/socket metadata used to derive the profile sidecar. The five legacy scenes
inside the runtime document remain the compatibility fallback. From the repository
root, synchronize the direct route and verification sidecars with:

```powershell
.\authoring\regenerate.ps1
```

CI and packaging use the non-writing parity check:

```powershell
.\authoring\regenerate.ps1 -Check
```

The check is local and fail-closed; it has no sibling Studio or npm dependency. The
generator updates the `routes` array in
`dist/OSF/SuitProtocol/suitprotocol.routes.osf.json` plus
`authoring/generated/scene-ids.json` and `profiles-default.json`. Do not hand-edit
those outputs.

Helmet ownership stages carry anchored `sound` lanes for
`Sound/OSF/SuitProtocol/seal.wav` and `unseal.wav`. These remain listener-relative
and fire at the same semantic marks as the stable `suitprotocol.audio.*` cues.

All generated scene marks use exact integer animation frames:

```text
atFrame = authoredFrame
```

Destroy marks use the transition event plus `holdFrames`. The v10 Stowed exit uses one
hold frame so OSF delivers `suitprotocol.stow.handoff` before destroying the scene
prop; the native persistent stow is therefore installed first.

Head -> Held attaches the hand prop and requests the equipped-helmet hide together at
frame 25. Held -> Head reveals the equipped helmet at frame 56 and keeps the hand prop
registered through frame 58. Its destroy mark is also authored at frame 58
(`holdFrames: 2`): timed side effects run after that frame's pose, removing the prop
before the carrier departs the head at frame 59. There is therefore no authored empty
interval in either direction.

The overlap is intentional and registered: Studio keys `R_AnimObject1` exactly to the
equipped `C_Neck` socket for frames 25-27 in Head -> Held and frames 56-58 in Held ->
Head. Starfield may render both copies while its equipment actor value catches up, but
their socket world transforms remain identical until only the new owner remains.

Definition version 10 treats Held as a transient presentation station. Every unseal
and the stand-alone gesture plays the dedicated 90-frame `helmet_hold.af` once at
30 FPS, then exits through `held-to-stowed`. Sealing composes Stowed -> Held -> Head
without the loop stage, while countermand sealing selects Held -> Head directly.
The Held loop and both Stowed <-> Held transitions use the `rightArm` runtime mask so
Starfield continues driving the torso, head, and left arm. The Head <-> Held transitions
use the `arms` mask because their contact pose also guides the neck and head at the seal.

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
- Author integer event frames in Studio's direct route document; never maintain
  normalized `frame / 99` values by hand. The current composed clips retain their documented frame-10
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

Use one unisex set with matching Held endpoints. The helmet GLB is optional and
Blender is not part of this workflow.

Routes binds the five assets the Suit scenes play: `helmet_head_to_held.af`,
`helmet_held_to_stow.af`, `helmet_stow_to_held.af`,
`helmet_held_to_head.af`, and `helmet_hold.af`.

#### Held station loop

The hold is the Held station loop, not the `held-to-stowed` exit transition:

1. Open **Routes**, select the Held station's **Hold loop**, and click **Start loop
   in Animate**.
2. Studio creates a 90-frame, 30 FPS project with the shared Held pose already
   keyed at both ends. Author the motion between those keys, then use the
   loop-seam drift/blend/preview tools until the seam is clean.
3. Click **Add to Library**. Studio validates and files the normal-speed `.af` and
   automatically binds that library clip back to the Held station loop.
4. Keep the library entry's Data-relative game path at
   `OSF/SuitProtocol/Animations/helmet_hold.af`, use **Download .af** for the release
   file, then export the route again. The checked-in release file already uses this
   binding and is included in the package allowlist.

**Link existing loop** remains the advanced fallback for an already-filed clip;
**Attach project in Animate** adopts a saved stand-alone project. Neither workflow
should bind the loop clip to the `held-to-stowed` edge: that edge is reserved for
the finite exit event and handoff policy. The `.af` is an authored release input,
not a regeneration output.

#### Head → Held

1. In OSF Studio, open **Animate** and click **Import…**.
2. Choose `dist/OSF/SuitProtocol/Animations/helmet_head_to_held.af`.
3. In Simple mode, open **Helmet animation** and click **Blend end into Hold**.
4. Studio keeps the imported animation as the Base layer. It creates identity
   adjustment keys 18 frames before the end and shared-Hold keys on the final
   frame, so only that edge changes.
5. Scrub the final 18 frames, select the body/hand bones that need work, and
   adjust those keys. Keep `R_AnimObject1` as the helmet carrier.
6. Export the result as `helmet_head_to_held.af`.

#### Held → Head (or Stowed)

1. Import `dist/OSF/SuitProtocol/Animations/helmet_held_to_head.af`.
2. Click **Blend start from Hold**.
3. Studio keys the shared Hold pose on frame 0 and returns to the untouched base
   clip by frame 18. Polish that short opening blend, then export
   `helmet_held_to_head.af`.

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
