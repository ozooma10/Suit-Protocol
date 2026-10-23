# Helmet motion variations

Updated 2026-10-23. The local animation pack contains six AFs and seven scene
routes (15 Animation nodes): the five accepted base scenes and two Heller equips.

## Behavior

- Equip alternates Lin and Heller. If the other actor equipped within 20 seconds,
  choose the opposite family. Heller's contact clip is 135 frames / 4.467 seconds;
  Lin remains 165 frames / 5.467 seconds.
- Removal, dialogue pauses and the brief-hold hotkey use the original helmet hold.
  A held reversal enters the selected Lin/Heller equip directly.
- Equip choices commit only after a successful scene start. Deferral/failure does
  not consume a choice. History resets on world load and keys each slot by actor
  ID so a newly bound companion does not inherit another's history.
- The existing two-second companion stagger remains. Safety fallback, real armor,
  rendering ownership, hotkeys and settings retain their existing behavior.

The experimental side carry and left-hand face/chin gesture were removed after
in-game review. Removing the 100-degree forearm twist required a shoulder pose
that held the arm too far out. Their four AFs, eight scene routes, carry selection
and carry-phase tracking are no longer shipped or generated. The original hold
and Lin/Heller AFs are unchanged.

## Authored motion

`helmet_held_to_head_heller.af` uses fitted MQ101 Heller F2510-2632 with a 12-frame
entry pose and arm-clearance IK. Handoff/reveal/commit occur at F73, with prop
destruction at F75. Hair fades out from F64. Removal still uses the accepted Lin
contact and cues. Both equip families use `upperBody`; the original hold uses
`rightArm`. Every attachment repeats the existing model-fit cue. No original
quest AFX is deployed.

## Reproduction and evidence

Set `SUIT_GLB2AF` to the local glb2af checkout, then run:

```powershell
python authoring/build_motion_variations.py --preview --mesh-converter path/to/MeshConverter.py --promote
python authoring/build_variation_scenes.py
python authoring/build_variation_scenes.py --check
python -m unittest discover -s test -p test_af_motion.py
```

The motion generator requires the pinned fitted Heller preview, human rig,
alignment report, CALUMI and native importer. Only the Heller AF is promoted.
`build/motion-variations/report.json` records source/output hashes, half-frame
round-trip errors and fitted handoff checks. `motion-preview.png` shows the
Constellation shell, arm joints and approximate head/torso outlines.

Removal evidence and deployment backups are under `build/remove-carry-20261023/`.
Core tests cover equip selection, all seven routes' presentation coverage,
original-hold reversal, interruption cleanup, hair visibility and sound timing.
The production build, 163 core tests, five Python motion tests and 15-node scene
generator check passed. The retained nodes and six AFs are unchanged. Deployment
updated the DLL, scene document and credits, and removed the four obsolete AFs
with Starfield closed and the shared runner lock held. Retained clips, sounds and
the installed profile were hash-verified unchanged. These checks do not render
the game.

Fresh in-game acceptance remains open for the resulting original-hold-only
selection and Lin/Heller variety while walking, in dialogue and after interruption.
