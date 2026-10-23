# Vanilla motion candidates for Suit Protocol

Surveyed 2026-10-22 against the installed Starfield 1.16.244.0 assets.

The strongest next addition is **Heller's distinct helmet equip**, followed by
**a relaxed helmet carry** and **occasional left-hand face/chin gestures after
removal**. The opening cinematic also contains **paired backpack preparation**
that could give the player and companion a substantially different interaction.
There is no newly confirmed, ready-to-use vanilla helmet removal in this survey.
A reversed Heller variant would be new authoring work, as the current removal is.

Implementation follow-up: the direct chargen-base comparison found its initial
arm pose already matches the existing hold. The implemented lower carry instead
uses NoHelmet01's relaxed right arm with an authored forearm roll and the existing
fitted grip. Heller equip and a shortened left-hand gesture are also implemented;
see [motion variations](MOTION_VARIATIONS.md). The survey below records the
original candidate assessment, before that mesh/pose comparison.

## What was inspected

- Indexed the base Animations, Meshes01, Meshes02, MeshesPatch and Misc archives,
  both ShatteredSpace Main archives, and eight installed `SFBGS* - Main` archives.
- Found 15,982 human AF records: 14,495 outside `_1stperson` paths, including
  13,793 from the base Animations archive. These counts include camera/helper,
  combat and partial/additive files; they are not counts of usable new actions.
- Read the human AFX sidecars and searched names, prop events and sound markers
  for helmet, backpack, suit, adjustment and related action clues. There are
  886 AF records under `/scenes/` paths across the scanned archives.
- Decoded 32 distinct base-game AFs, examined 37 motion windows in front/side
  skeletal contact sheets, and compared Lin/Heller together in their original
  synchronized scene coordinates.
- All 32 source AFs passed the existing OSF native importer. The preview rig's
  bytes match the installed archive. This proves importability, not helmet fit,
  correct additive composition, graph behavior or acceptance in game.

The broad pass is an asset/metadata scan, **not a visual review of every clip**.
No DLC candidate displaced the base-game shortlist. Facial animation archives,
third-party mods and gameplay capture were outside this scan.

Private evidence is in `build/vanilla-motion-survey-20261022/`:
`inventory.json`, `decoded-candidates.json`, `native-import-results.json`,
the original source extracts and `survey-1.png` through `survey-8.png`.
The offline preview script is `authoring/local/vanilla-motion-survey/inspect_motion.py`.
Extracted game assets remain in ignored local/build folders.

## Shortlist

All paths below are relative to `meshes/actors/human/animations/` in
`Starfield - Animations.ba2`. Frames are zero-based and inclusive, at 30 fps;
duration is `(lastFrame - firstFrame) / 30`. Crops marked as search windows
are not finalized blend boundaries.

| Priority | Source | Motion and useful role | Authoring needed |
|---|---|---|---|
| 1 | `scenes/mq101_001_miningscene/animstart_heller.af`, F2510-2632, **4.067 s** | A second two-hand helmet lift, seating and hand-lowering sequence. Different timing and silhouette from the shipped Lin crop. | Fit/rebase its `AnimObjectA` carrier, bridge from the current held pose, and author helmet/hair cues. Native helmet handoff is F2571, crop F61. An older local fitted preview already exists; its current production suitability has not been requalified. |
| 2 | `chargen/idle_background.af`, F0-141, **4.700 s**; `idle_flavor01_background.af`, F0-290, **9.667 s**; `idle_flavor02_background.af`, F0-220, **7.333 s** | Relaxed right-side helmet carry with small body/head/arm variations. Useful for the held pause, dialogue or the photo gesture. These background flavors are standalone motion, unlike Unity's additive versions. | Rebase `AnimObjectB`, fit the helmet/grip, and author transitions to/from the existing front-held pose. The full flavor durations need not extend every automatic change. |
| 3 | `melee/unarmed/relaxed_standingthinking_nohelmet01.af`, F0-220, **7.333 s**; `relaxed_standingthinking_nohelmet04.af`, F0-257, **8.567 s** | Left hand rises toward the face/chin while the right arm remains relatively free. Candidate for an occasional bareheaded gesture while the right hand carries the helmet. | Trim the sustained thinking hold, preserve the occupied right hand, and check head/hair contact. These are thinking gestures, not verified sweat wipes or visor cleaning. |
| 4 | Both MQ101 mining-scene files, synchronized. Lin adjustment search F2535-2630, **3.167 s**; Heller adjustment search F2990-3105, **3.833 s** | The actors help with each other's backpacks as the other equips a helmet. A companion assists with gear, then the player returns the favor. The most distinct interaction found. | A paired, stationary scene with actor alignment, distance/obstruction checks, fitted pack contact and interruption handling. The two search windows are separate beats; pair both actors at the same source frames. Do not treat the helper's motion as a solo self-adjustment. |
| 5 | `melee/unarmed/relaxed_lib_deepbreaths_m01.af`, **3.967 s**; `relaxed_lib_deepbreaths_l04_relaxation.af`, **5.633 s** | Potential short decompression/relief beat after a safe arrival and helmet removal. | Both are explicitly **Additive** in AFX. Compose with the correct base or bake a complete clip before evaluating the final motion; raw skeleton previews show deltas only. Lower confidence than the standalone candidates. |

For priority 4, the Lin file is
`scenes/mq101_001_miningscene/female/animstart_lin.af`; Heller's is the same
path as priority 1. The authored foley markers are
`QSTMQ10107LinAdjustBackpackOneshot` at F2582 and
`QSTMQ10109HellerAdjustBackpackOneshot` at F3025.
Lin's prop events name `AnimObjectMQ101BackpackHeller`, and Heller's name
`AnimObjectMQ101BackpackLin`. The paired skeleton comparison supports the
partner-oriented interpretation.

Useful previews:

- [Heller equip and opening-cinematic windows](../build/vanilla-motion-survey-20261022/survey-1.png)
- [Carry poses and bareheaded gestures](../build/vanilla-motion-survey-20261022/survey-6.png)
- [Both actors during backpack adjustments](../build/vanilla-motion-survey-20261022/paired-backpack-context.png)
- [Tighter backpack adjustment search windows](../build/vanilla-motion-survey-20261022/survey-8.png)

The previews show skeletons and carrier origins, not helmet meshes. Their
cameras follow COM for readability; they do not demonstrate stationary playback.

## Useful material with narrower value

**Short helmet finishing checks.** Heller's native handoff is F2571 and Lin's
is F3017. Their following hand motions could supply brief seating/chin-adjustment
finishes while the helmet stays on. This reuses portions of the two equip sources;
it does not establish a third independent equip animation. Stable worn contact,
the crop boundaries and release timing would need separate authoring.

**Other bareheaded gestures.** `relaxed_standingthinking_nohelmet02/05/06/07`
use the right hand near the face/chin. They fit better after stowing; playing them
unchanged while the same hand holds the helmet would carry it into the face.
`nohelmet03` also includes a left-hand face gesture but is longer, 10.733 s.

**Heller picks up a helmet.** F1790-1920 is a 4.333 s search window around the
F1841 `QSTMQ10103HellerPickupHelmetOneshot` marker. He bends and reaches toward
an external helmet before bringing it up. This could support a future placed-helmet
interaction, but it does not match today's helmet-on-hip source position.

## False leads and duplication

- `relaxed_standingthinking_helmet01` through `05` are mostly weight shifts,
  looking and hands-on-hips poses. The decoded samples do not show helmet
  removal, visor wiping or latch operation. The word "helmet" identifies a
  helmet-compatible gesture family, not a helmet manipulation action.
- `furniture/unityastronaut/poseatoposeb.af` and `posebtoposea.af` are **6.567 s
  turns**, with a 180-degree shoulder-facing change between endpoints. They
  are not hand swaps or additional removal/equip actions. Preserve that distinction
  before considering them for an in-place upper-body scene.
- Unity `idle_flavor01/02` and their `_poseb` equivalents are additive and sparse
  (29/32 decoded tracks). The A/B flavor files are byte-identical for each number.
  Counting those names as four new independent actions would be misleading.
- Unity's ordinary idle and the chargen background idle are near duplicates:
  after removing COM translation, sampled head/chest/wrist/foot positions differ
  by at most about 1.47 mm at ten-frame intervals. Unity A/B idle comparison is
  within about 0.60 mm under the same check. These are sampled skeleton comparisons,
  not exhaustive curve identity proofs.
- `furniture/scenes/mq101_010_givewatch/enterfromstand.af` (6.667 s) retrieves and
  offers an object; its 2 s idle holds the offering arm out. It is not an established
  wrist-device or glove-check action. Repurposing it would require new choreography.
- Original AFX files contain quest, gear, prop, lighting and audio instructions.
  They are evidence for timing; they must not be copied beside cropped player clips.

## Recommended first variation pass

1. Keep Lin and add Heller as two complete contact-motion families. Prototype
   Heller removal separately; reversing equip does not establish a good removal.
2. Add a side-carry option with the chargen base and its two flavors, with a fitted
   bridge from the existing held pose. Avoid imposing their full 7-10 s duration
   on every doorway transition.
3. Add a rare left-hand bareheaded gesture in a settled, breathable idle moment.
   Start with `NoHelmet01`, where the right hand can retain the helmet grip.
4. Treat the paired backpack preparation as a separate optional companion feature.
   It is more expressive, but it needs stationary scene admission and paired cleanup.

Choose a compatible motion family when a transition begins and retain it through
handoffs and reversal. Avoid selecting a random clip independently at each stage.
Prevent immediate repeats when another fitted family is available, and let player
and companion use different variants while respecting the existing stagger.

Keep exposure sealing and interruption recovery fast. Flavor belongs in safe
settled moments and should not postpone protection or add a long mandatory pause.
The existing `Head <-> Held <-> Stowed` render-only contract, real equipped helmet,
fitted carrier continuity and cue-gated commits still apply. More expressive
torso/head/left-arm motions also need deliberate mask selection; the current
right-arm-only hold mask will not display their entire performance.

This survey changed no runtime code, shipped AF/JSON files or installed payload.
No game session was launched. Final helmet geometry, hair clearance, mask blending,
paired alignment and live interruption behavior remain untested for these proposals.
