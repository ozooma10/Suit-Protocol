# Helmet motion variations

Implemented 2026-10-22. The local animation pack contains ten AFs and fifteen
scenes. The five accepted base scenes remain intact, with ten derived variants.

## Behavior

- Equip alternates Lin and Heller. If the other actor equipped within 20 seconds,
  choose the opposite family. Heller's contact clip is 135 frames / 4.467 seconds;
  Lin remains 165 frames / 5.467 seconds.
- Removal and the brief-hold hotkey choose the existing hold, a lower side carry,
  or a side carry with a left-hand face/chin gesture. Front/side choices alternate
  and avoid the other actor's recent carry. Gesture opportunities occur once per
  four successful starts, offset between player and companion, with at least
  45 seconds between an actor's gestures and no matching recent partner gesture.
- Choices commit only after a successful scene start. Deferral/failure does not
  consume a choice. History is cosmetic, resets on world load, and keys each slot
  by actor ID so a newly bound companion does not inherit another's history.
- The existing two-second companion stagger remains. Safety fallback, real armor,
  rendering ownership, hotkeys and settings retain their existing behavior.

## Authored motion

| Output AF | Frames / seconds | Derivation |
|---|---|---|
| `helmet_held_to_head_heller` | 135 / 4.467 | Fitted MQ101 Heller F2510-2632, 12-frame entry pose, clearance arm IK |
| `helmet_held_to_side` | 19 / 0.600 | Smooth pose bridge from existing held endpoint to lower carry |
| `helmet_side_hold` | 55 / 1.800 | NoHelmet01 right arm F0-54, final 12 frames eased back to the initial pose |
| `helmet_side_gesture` | 108 / 3.567 | NoHelmet01 F0-35, 10-frame blend to F85, F86-135, 12-frame blend to F220 |
| `helmet_side_to_held` | 19 / 0.600 | Reverse of the entry bridge |

The original chargen-base candidate starts in the same arm pose as the existing
hold; the mesh comparison exposed that it would add little visible variety.
The final lower carry uses NoHelmet01's relaxed right arm instead. A 100-degree
forearm roll turns the occupied hand and helmet together, moving the shell clear
of the thigh in the offline preview. The wrist-local grip, fingers and carrier
relationship are retained. The gesture preserves this occupied right arm while
the left arm, spine and head perform the shortened source motion.

Side sequences take 3.0 seconds including their bridges; gesture sequences take
4.767 seconds. The gesture's longer pause only affects a helmet already in hand.
Heller's handoff/reveal/commit/sound occur at F73, with prop destruction at F75.
Hair fades out from F64. Removal still uses the accepted Lin contact and cues.

Side carry uses a right-arm mask; the gesture and both equip families use the
upper-body mask. A held reversal from the side first returns through the 0.6-second
bridge before the selected equip. The return bridge retains the hold window
until the stow stage closes it. Every attachment repeats the existing model-fit
cue, including the additional stages. No original quest AFX is deployed.

## Reproduction and evidence

Set `SUIT_GLB2AF` to the local glb2af checkout, then run:

```powershell
python authoring/build_motion_variations.py --preview --mesh-converter path/to/MeshConverter.py --promote
python authoring/build_variation_scenes.py
python authoring/build_variation_scenes.py --check
python -m unittest discover -s test -p test_af_motion.py
```

The generator requires the pinned fitted Heller preview, human rig, accepted hold,
survey's NoHelmet01 extract, alignment report, CALUMI and native importer. The
new files alone are promoted. `build/motion-variations/report.json` records source
and output hashes, half-frame round-trip errors, fitted handoff, carrier seams
and wrist-local grip checks. `motion-preview.png` shows the actual Constellation
shell with arm joints and approximate head/torso outlines.

Native import, numerical contact/continuity checks and scene-cue core tests pass.
The core tests exercise variation selection, gesture cooldown, all fifteen
scenes' presentation coverage, held reversal and interruption cleanup. The
plugin compiles with production settings. These checks do not render the game.

In-game acceptance remains open: player and companion variety, Heller hair/rim
clearance, side-carry glove/thigh clearance across outfits and helmet models,
walking/upper-body mask blending, reversal partway through each bridge, dialogue,
weapon interruption and save/load cleanup. No game session was launched for this
implementation.
