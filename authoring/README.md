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

## Helmet fit survey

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
python authoring/survey_helmet_fits.py `
  --manifest authoring/local/helmets.csv `
  --assets authoring/local-assets `
  --mesh-converter "$env:APPDATA/Blender Foundation/Blender/5.1/scripts/addons/tool_export_mesh/MeshConverter.py" `
  --reference-report build/helmet-contact/alignment-report.json
```

`--reference` selects the helmet the deltas are measured against. It accepts an
EditorID, a FormID or a ground NIF name, and defaults to
`spacesuit_constellation_helmet_go.nif`. `--reference-report` instead uses the
`headFromGround` already baked into the AFs, and the summary records how far the
recomputed Constellation fit is from it.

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
