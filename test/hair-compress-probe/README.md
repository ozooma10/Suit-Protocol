# Hair compression probe (faceBone scale), 2026-10-17

## Current production candidate

The normal runtime now uses `Integration/HairCompression.*`, with a scalar
override inside the engine's locked Hat/HideEar recompute. The older frame-drain
array writes and bone scaling below are historical probes. Cues use equip
F24/F33 and removal F62/F96/F105; the earlier F86 partial release still let the
short fringe approach the rim. See `authoring/SCENE-CONTRACT.md` and
`docs/IMPLEMENTATION_STATUS.md` for the current validation boundary.

`make_probe_scene.py` now copies/replaces those cues from the shipped document.
`--no-fade` creates a private comparison without the six opacity cues; it uses
the ordinary DLL. Do not use the old probe DLL for production acceptance.

Question: can Suit Protocol make the helmet visibly *compress* scalp hair, and
let it relax back on removal, instead of only fading it? This probe tests the
cheapest runtime route. It needs no authored meshes and no skin redirect.

Status: **route proven, look partly accepted** (run
`build/arrival-acceptance/artifacts/20261017-164423-988-SuitProtocolArrival`).
Do not deploy as a feature. See [Results](#results-2026-10-17).

## Results, 2026-10-17

This was a disposable background run in the Suit Protocol Arrival Testing
profile. The probe DLL was staged only in `Suit Protocol Arrival - Harness`
(SHA-256 `79BA2724…DD32`) and removed afterwards. Helmets were hidden with
`ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV 1`. No crash; the
`_crash.log` holds only handler-install lines.

| Question | Answer |
| --- | --- |
| Which hair mesh does the player render? | The `_facebones` variant. The runtime skin array (`BSSkin::Instance` at geometry+0x1B0, bone pointers at skin+0x18) of `Human_Male_Hair_Messy_Business` lists the same 24 bones in the same order as the nif, which confirms the offline weight table. `Human_Female_Hair_Viking_Braids` has 58 bones, including `Cloth_LOW_F_*` braid bones. |
| Are the faceBones in the actor rig? | Yes. There are 46 faceBones in the player `BGSModelNode` (254 rig bones male, 313 female), and all 5 profile bones matched in both. |
| Does the engine overwrite the write? | No. About 60–72 frames per second persisted, with **0 overwritten**, from the main-thread frame drain. The game does not re-pose these bones while idle. |
| Does the world buffer follow? | Yes. World scale equals local scale, with one frame of latency during ramps. |
| What else shares the bones? | `Human_Male_Head` (53 bones, including all three crown bones) and `Human_Male_Eyebrow_Connected` (`HeadFore1`, both temples). |
| Ramp / restore | Smoothstep ramps up and down over 2 s were continuous. Restore wrote local scale back to exactly 1.0 and matched the baseline. The rebind after `sexchange` + `ChangeHeadPart` was clean. |

Visual (`sheet-*.png` in the run folder; the idle head motion means poses differ
slightly between shots):

- **Default profile (0.85 / 0.90 / 0.92 / 0.95):** subtle but real. From
  behind, the silhouette narrows toward the crown and more scalp edge and ear
  show at the sides.
- **Strong (`HeadTop` 0.7, `HeadBack` 0.8, `HeadFore1` 0.85, temples 0.92):**
  reads clearly as hair pressed down. Messy Business's front tuft and crown
  flatten while eyes, nose and jaw stay unchanged. On Viking Braids the crown
  and braid band pull in and lower while the hanging length keeps its width,
  which is the intended hat-hair look.
- **Defects at strong:** the female front hairline recedes and exposes
  forehead and temple skin, and the ear tips poke through the narrowed side hair
  because the ear bones are unscaled. `HeadFore1` and the temples want much
  gentler factors than the crown, possibly paired with a small downward
  translation instead of scale.

Not tested: bald or buzzed styles (skull deformation by itself), first person,
helmet scenes with real motion, modded hair (which may ship only the `C_Head`
variant), NPCs, and whether facial animation (dialogue, lip sync) re-poses
these bones. The idle frame-drain write needs that last check before it is
trusted.

## Verdict on bone scale, and the `Hat` perf morph, 2026-10-17

In the fade-free scene run, the user judged bone-scale compression not
particularly effective. The cues fired correctly on every equip and removal.
The clipping, however, is in hanging length driven by `NeckBack`, `C_Head`, the
neck and the cloth bones, which bone scale cannot move. The better route is
Bethesda's own authored hat-hair shape:

- Every vanilla hairstyle's **performance** morph set
  (`meshes/morphs/human/<sex>/performance/<style>/[part/]morph.dat`) contains a
  `Hat` morph: 96 of 131 sets, every hair, tie and bead mesh, and no beard or
  jewelry mesh. The **head** sets (male and female) also have `HideEar`.
- Magnitude, as fp16 metre deltas: Messy Business M moves 87% of its vertices,
  max 4.4 cm, p95 2.4 cm, net slightly down. Viking Braids F moves 73%, max
  **18 cm**, p95 3 cm, so the braid length itself is repositioned. Compare
  `jawOpen` at under 1 cm.
- The engine knows the channel: a static table of 104 perf morph names at
  `0x145F8D5E0` (16-byte entries, initialized by `0x14021A540`), with `Hat`
  at index 101 (`0x65`) and `HideEar` at 102. `0x142BE2180` builds each morph
  file's channel → file-morph remap against this table (searches 0x68 names).
- Weights live in the renderer's data-oriented storage: RTTI
  `StorageTable::MorphData::Storage` with column `PerformanceMorphWeights`
  (`AsyncTableColumn` ID 872142, host memory ID 872226). This is the same
  storage system as the working hair-only Model fade.

### RE pass and `Hat` probe results, 2026-10-17

The full facts, addresses and IDs are in the OSF RE module
`rendering.perf_morph_hat`. In short:

- Per-actor weights live in `BSFaceGenAnimationData` ("FAD"), a refcounted
  pointer at **`BSFaceGenNiNodeSkinned`+0x180**. It is not in any extra-data
  list. It holds two 104-float channel arrays, at +0x18 and +0x1B8.
- **Facial animation rewrites the expression channels every frame.** Over 360
  frames, 48 channels changed. `Hat`, `HideEar` and `Mask` (101–103) are not
  animated; the engine derives them each tick from a hat-source bitmask (+0x379).
- **Vanilla hats already use it.** Native setter `0x140D86CC0` (ID 69534)
  flips bit 0 (Hat), bit 1 (HideEar) or bit 3 (Mask). Equipping
  `Clothes_Baseball_Cap_01` (`0019219C`) drove `Hat` to 1.0 in both arrays;
  unequipping returned it to 0. The native path is binary: 1.0 or 0.0, no ramp.
- **A frame-drain write of any weight renders.** The engine re-asserts the
  channel every tick, but captures show the morph applied and stable across a
  16 ms burst. Messy Business's crown flattens; Viking Braids' temple strands
  sweep back. Restore is clean. Writing array B alone also worked; A alone was
  inconclusive from the camera angle. Write both.

`HairHatProbe` (same probe build) is driven by
`SFSE/Plugins/SuitProtocol/hair-hat-probe.txt`. Each line is
`<id> <mode> <value> [arrays] [channel]`:

| Mode | Effect |
| --- | --- |
| `0` | Restore |
| `1 v` | Weight `v` now |
| `3 s` | Ramp to 1 over `s` seconds |
| `4 s` | Ramp to 0 over `s` seconds |
| `5` | Dump FAD location and nonzero channels |
| `6 s` | Sample which channels the engine changes for `s` seconds |

`arrays` is 1 (+0x18), 2 (+0x1B8) or 3 (both, the default). `channel`
defaults to 101 (Hat); 102 is HideEar. The probe also exposes `SetTarget`, so
it can take over the `SetHairCompression` cue channel. Not done yet: routing the
cues to it, a staged ramp (about 0.25, then full) ahead of the fade, `HideEar`
for the ear tips, and modded hair coverage.

### Staged `Hat` + `HideEar` cues, 2026-10-17

In the probe build, `SetHairCompression` now drives `HairHatProbe` (Hat and
HideEar together, both arrays). The bone-scale probe is request-file only. Two
new `Protocol` cues, covered by `TestHairCompressionCuesAndCleanup`:

- `hair.compress_approach`: 0.25 over 0.30 s.
- `hair.relax_partial`: 0.25 over 0.30 s.

`hair.compress` is now 1.0 over 0.25 s. The probe scene puts
`compress_approach` at F44 and `compress` at F52 on equip, and on removal
`compress_hidden` at F62, `relax_partial` at F74 and `relax` at F86.

Run `20261017-175616-479` (with the fade): cues landed on frame at 30 fps in
both directions, for male Messy Business and female Viking Braids.

- **Removal:** reads as pressed hat hair under the rim. Viking Braids is flat
  and tucked behind the ear, and nothing pokes through. As the release starts
  (about F91), Messy Business's front fringe briefly meets the shell's front edge,
  which suggests starting `relax` later, around F96.
- **Equip:** subtle on short hair. The rim already reaches the hairline by
  about F33, earlier than the F44 approach.
- **Spacesuit helmet:** natively sets **HideEar = 1** but not Hat. Restore now
  writes the engine's own hat-source values (+0x379 bits) instead of values
  captured while a helmet was worn.

Generate the scene with `--no-fade` to judge the morph without the opacity
fade.

Orphaned-FAD bug, found in the user-driven fade-free run (`20261017-180111-753`).
A removal cancelled right after the F62 handoff rebuilt the facegen node, and
with it the FAD, under the same actor root. The probe kept writing the retired
FAD: valid memory, but no longer driven or uploaded. The sign is
`persisted` instead of `overwritten` in the probe's report. Nothing showed. The
probe now confirms `BSFaceGenNiNodeSkinned`+0x180 every tick and rebinds,
logging `facegen FAD changed`. Verified after a helmet cycle: writes are
re-asserted by the engine (live) and Messy Business's crown visibly lowers at
Hat = 1 (`20261017-181037-894`, `sheet-v.png`). A production path needs the
same identity check.

Shipping risk: the override relies on frame order that was observed (engine
re-assert, then our drain write, then render), not proven. The native bit is the
safe endpoint, for example holding it on while helmeted. A ramp still needs the
per-tick write, or a write at a proven point.

## Scene-cued compression (probe build), 2026-10-17

The helmet scenes now drive compression alongside the opacity fade. The cues
are probe-only. `make_probe_scene.py` writes a copy of the shipped scene
document with three cues added to both variants of each contact clip. The dist
JSON is not modified.

| Clip | Cue | Frame | Effect |
| --- | --- | --- | --- |
| equip `helmet_held_to_head.af` | `suitprotocol.hair.compress` | F50 | Ease to full over 0.30 s, complete as the rim arrives. `hair.fade_out` F59 and the seat F71 are unchanged. |
| removal `helmet_head_to_held.af` | `suitprotocol.hair.compress_hidden` | F62 | Full instantly, under the worn helmet (with `fade_hidden`). |
| removal | `suitprotocol.hair.relax` | F78 | Ease back over 0.60 s. Hair fades in compressed from F67 and relaxes once the mirrored arc has raised the rear rim (removal F74 equals equip F60). |

`Protocol` handles the cues for the active scene only, and relaxes the hair on
every path that already restores the fade. Completion, restore, interruption
and reconcile relax over 0.60 s; loading relaxes immediately. Equip completion
therefore relaxes under the seated helmet. `IRuntime::SetHairCompression` is a
no-op in the normal plugin. Only `SUIT_PROTOCOL_HAIR_COMPRESS_PROBE` forwards it
to `HairCompressProbe::SetTarget`. Covered by
`TestHairCompressionCuesAndCleanup`.

Cue profile, now the probe default: `HeadTop` 0.75, `HeadBack` 0.83,
`HeadFore1` 0.95, temples 0.98. The crown and back are close to the strong
setting that read well. The forehead and temples are much gentler than either
tested setting, because they carry the hairline, brows and skin. The request
file still overrides the profile, and the cues pick up whichever profile is
current.

Build and stage:

```powershell
python test/hair-compress-probe/make_probe_scene.py
xmake f -y -m releasedbg -o build/hair-compress-probe --hair_compress_probe=y --hair_fade_probe=n
xmake build -y "Suit Protocol"
xmake f -y -m releasedbg -o build/revival --hair_compress_probe=n --hair_fade_probe=n
```

Into `MO2/mods/Suit Protocol Arrival - Harness/` (which outranks
`Suit Protocol` in the Arrival profile):

- `SFSE/Plugins/Suit Protocol.dll` and `.pdb` from
  `build/hair-compress-probe/windows/x64/releasedbg/`
- `OSF/SuitProtocol/suitprotocol.osf.json` from
  `build/hair-compress-probe/scene/`

Remove all three afterwards. To judge compression on its own, generate the
scene with `--no-fade --out build/hair-compress-probe/scene-nofade/OSF/SuitProtocol/suitprotocol.osf.json`.
That drops the three `hair.fade_*` cues, so hair stays opaque and clips through
the shell as it did before the fade.

First cued run (`20261017-171325-872`, with the fade): the removal cues fired on
schedule at 30 fps (`compress_hidden` F62, `fade_in` F67, `relax` F78, relaxed
0.6 s later). The helmet handoff rebuilt the player rig three times within
60 ms (254 → 257 → 245 bones). The probe rebound and re-applied each time. The
overlapping fade made the compression itself hard to judge. In game, toggle
`player.setav ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV 1/0` to play
removal and equip. Look for `[HairCompressProbe] cue target` lines, then burst
capture around the contact frames.

Not yet run in game. Open questions: whether F50 compression is visible before
the shell covers it (it should read as the helmet pressing the hair), whether
the 0.60 s relax from F78 overlaps the rim, and how much the brow change shows
through the visor when equip completion relaxes under the seated helmet.

## Why this route

Vanilla hairstyles ship two meshes, for example
`meshes/actors/human/mesh/hairs/messy_business/`:

| File | Skin bones |
| --- | --- |
| `messy_business_m.nif` | `C_Head`, `C_Neck_Twist`, `C_Neck1`, `C_Chest`, clavicles |
| `messy_business_m_facebones.nif` | `faceBone_C_HeadTop`, `faceBone_C_HeadBack`, `faceBone_C_HeadFore1`, temples, forehead, ears, brows, cheeks, jaw, neck, plus `C_Head`/`C_Neck*` |

The `_facebones` variant is weighted to scalp-local bones. OSF Animation shows
that faceBone nodes are ordinary entries in the actor `BGSModelNode` rig, and that
writes to `rig->local` slots render (`Graph.cpp`; the native translation setter
0x142BE9ED0 writes node local and the rig local slot). Scaling those bones should
shrink hair volume toward each bone's pivot, which is the GTA `MH_Hair_Scale` idea,
using weights Bethesda already authored.

Offline weight check on the Messy Business `_facebones` hair geometry
(`geometries/280bc980614b864efbc6/49a53770b493b529b8da.mesh`, 19,168 vertices,
8 weights per vertex). This assumes the nif string order equals the skin bone
index order, and the resulting distribution is consistent with that:

| Bone | Share of skin weight |
| --- | --- |
| `faceBone_C_HeadBack` | 30.5% |
| `faceBone_C_HeadTop` | 28.4% |
| `faceBone_C_HeadFore1` | 13.0% |
| `faceBone_C_NeckBack` | 6.5% |
| `faceBone_L/R_Forehead` | 5.4% / 5.2% |
| `C_Head` | 1.2% |
| everything else | under 2% each |

76.7% of vertices have at least half their weight on the default profile
bones; 35.7% have 95% or more. The fringe and hairline sit mostly on the
forehead bones, which the profile leaves unscaled. The crown can compress while
the hairline stays put, which is the root-preserving behaviour the research
called for. Only one hairstyle was checked.

Unknowns this probe answers:

1. Which mesh the player actually renders: are the scalp geometry's skin bones
   the faceBones or only `C_Head`?
2. Does the engine re-pose faceBone local slots every frame (overwriting the
   write), or keep them?
3. Does the world buffer pick up the scaled local, so the GPU skin sees it?
4. Visually: does it read as compression, and how much does the skull/forehead
   deform with it? Head geometry is likely weighted to the same bones.

## What it does

`src/Integration/HairCompressProbe.*`, compiled only with
`SUIT_PROTOCOL_HAIR_COMPRESS_PROBE`. It runs from `TickHairVisibility` in the
frame drain on the player's third-person root only.

- **Bind:** verifies the root is a fade node and the `BGSModelNode` vtable
  matches, then matches the bone profile by name in `modelNode->nodes` and logs
  rest local/world transforms.
- **Write:** each frame, scales the rest local transform's uniform scale by
  `lerp(1, fullScale, amount)`, writing both the rig local slot and
  `node->local`. Before writing, it compares the slot with last frame's write to
  count `persisted` and `overwritten` frames. On overwrite it adopts the engine's
  new pose as rest.
- **Dump (mode 5):** lists every faceBone in the rig. For each facegen geometry
  it finds the `BSSkin::Instance` (vtable ID 498127) by a bounded guarded scan
  of the geometry, then finds the longest run of actor-rig node pointers in the
  instance, which is the skin bone array. It logs those bone names and flags
  scalp geometry and profile bones. If no array is found, it logs the raw instance
  qwords for RE.
- **Restore / load:** mode 0 or the end of a ramp to 0 writes rest back. A load
  discards everything without writing the retired rig.

The profile persists across rebinds until a new one is sent. In the
periodic report, `rest` world scale is captured at bind time, so it can show
the previous compression for one rebind. The local rest values are correct.

Default profile, scale at amount 1: `faceBone_C_HeadTop` 0.85,
`faceBone_C_HeadBack` 0.90, `faceBone_C_HeadFore1` 0.92,
`faceBone_L/R_Temple` 0.95.

## Build

```powershell
xmake f -y -m releasedbg -o build/hair-compress-probe --hair_compress_probe=y --hair_fade_probe=n
xmake build -y "Suit Protocol"
# then put the normal configuration back:
xmake f -y -m releasedbg -o build/revival --hair_compress_probe=n --hair_fade_probe=n
```

Output: `build/hair-compress-probe/windows/x64/releasedbg/Suit Protocol.dll`
and `.pdb`. Stage them only in a disposable or harness mod, never by the
`suit-protocol-deploy` target.

## Request file

`Data/SFSE/Plugins/SuitProtocol/hair-compress-probe.txt`. The file is polled
every 100 ms. Stage it before launch so MO2 maps it, then edit it in place. Each
request is one line:

```
<new positive id> <mode> <value> [<bone> <scale>]...
```

| Mode | Effect |
| --- | --- |
| `0 0` | Restore rest pose now |
| `1 v` | Compression amount `v` (0..1) now |
| `3 s` | Smoothstep ramp to 1 over `s` seconds |
| `4 s` | Ramp to 0 over `s` seconds, then restore |
| `5 0` | Dump rig faceBones and per-geometry skin bones |

Trailing `bone scale` pairs replace the profile, for example
`7 1 1 faceBone_C_HeadTop 0.7` tests only the crown.

Suggested sequence: `1 5 0` (dump), `2 1 1` (full), `3 0 0`, `4 3 3`,
`5 4 3`, then single-bone runs. Capture front, side and rear views at amount 1
with Messy Business (male) and Viking Braids (female), plus one bald or buzzed
style to see the skull deformation by itself.

## Reading the log

All lines are tagged `[HairCompressProbe]` in `SuitProtocol.log`.

- `bound rig: ... N/5 profile bones matched`: 0 means faceBones are not in
  the actor rig. The route is dead as written; look at the dump.
- `geometry '...' [scalp]: ... bones ...`: a scalp line containing
  `[profile bone]` means the hair is skinned to the bones being scaled. If
  it shows only `C_Head`/`C_Neck*`, the player renders the plain variant and
  scaling faceBones cannot move it.
- `frames persisted X overwritten Y`: Y≈0 means the write sticks. Y≈every
  frame means the engine re-poses faceBones after the frame drain. In that case
  the write must move to OSF Animation's compose hook (an API addition there), or
  into the authored helmet clips.
- `world S` vs `rest`: world scale tracking the local factor means the
  world buffer is recomposed from our local, so the skin should see it.

## Known limits

- Uniform scale only, about each bone's own pivot. Translation and per-axis
  squash are not tested, and pivot placement decides whether hair roots stay put.
- Head and scalp geometry likely share these bones, so the skull deforms too.
  That is hidden under the shell at equip but visible early in removal.
- Writes come from the main-thread frame drain, not the animation compose point.
  A torn transform for one frame is possible. This is acceptable for a probe, not
  for shipping.
- Player only, third person only. No first person, NPCs, modded hair, or
  interaction with the opacity fade or helmet scenes.
