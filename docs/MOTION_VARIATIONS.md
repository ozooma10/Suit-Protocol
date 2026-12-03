# Helmet motion variations

The local animation pack contains six AFs and nine scene routes (21 animation
nodes), including two Heller equips and two retained Constellation route aliases.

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
destruction at F75. Hair fades out from F64. Removal uses Lin's contact timing.
All removals sample one head-to-hand AF. The equipped mesh selects a cached
grip that blends around F63. See [helmet grips and Helmet Studio](HELMET_GRIPS.md).
Both equip families use `upperBody`. The original hold uses
`rightArm`. Every attachment repeats the existing model-fit cue. No original
quest AFX is deployed.

## Equip sound synchronization

Each equip family plays its original MQ101 helmet-equip Wwise event from the
installed game. The sound follows the selected
motion for both entry paths: stowed and held. Player and
companion use the same authored sound lane on their respective actor channels.

| Motion | Seated pose | Main recording peak | Local sound frame |
|---|---|---|---|
| Lin | F71 / 2.367 s | 1.87 s (~56 frames) | F15 / 0.500 s |
| Heller | F73 / 2.433 s | 1.16 s (~35 frames) | F38 / 1.267 s |

The full recording starts during the lift, before the visual helmet handoff.
`build_variation_scenes.py` places the main contact transient at the seated pose.
The original quest-marker conversion scheduled Lin at F27 and Heller at F40;
with the full recordings, their main peaks landed 0.403 s and 0.060 s after
seating. Following the reported late equip sound, cues moved earlier by 12 and
two frames respectively. No samples were trimmed, stretched or re-encoded.
The old generic seal cue is replaced. Removal uses assembled forward-playing
vanilla snippets (`helmet_unequip_foley.wav`). `build_removal_foley.py` places quiet
reach, hand contact, release, lining, and lowering sounds at F30/F55/F63/F75/F107.
The full 4.7-second mono track starts at F0, so its release peak coincides with the
unchanged F63 helmet handoff. Following the reported quiet removal, the mix is
raised uniformly by 8 dB to peak at -12 dBFS, with movement layers quieter
than the contacts, 15 ms edit fades, and no pitch or playback-speed change.
The custom hiss, whole Heller pickup, and reversed Lin audition are no longer
referenced. The removal cue requests the actor emitter; in-game timing, spatial
output, and mix balance remain pending user acceptance.
The equip events are `QSTMQ10108LinPutOnHelmetOneshot` and
`QSTMQ10106HellerPutOnHelmetOneshot`. They retain the original samples, speed,
authored mixing and seven-metre attenuation. `emitter:"role"` uses OSF Animation's
actor-following Wwise object for player and companion playback. Native MQ101
dialogue/filter/light events are not dispatched. The F15/F38 timing was accepted
in game; spatial playback and balance need fresh runtime acceptance.
Decoded-source measurements
are in `build/equip-sound-timing-20261023/timing.json`.

Hip pickup and stow now start their own mono foley tracks at F0. Their internal
contact peaks align with pickup F15 and stow F16; the clips peak at -17 and
-16 dBFS respectively. Short reach/lift/settle textures surround each contact,
without a seal hiss. `build_handling_foley.py` uses forward-playing, filtered and
faded vanilla pickup/putdown snippets at their original speed. The generator
adds these lanes to every matching stage, including Heller's pickup and the
brief-hold route. The stationary hold remains silent. Sources and frame-level
receipts are in `build/helmet-handling-audio-20261023/timeline.json`.

`authoring/experiments/build_sound_comparison.py` exports all six shipped motions plus complete route
playback to a self-contained Space visualization. Previous/Updated switches
removal gain and the new hip cues while preserving the same motion and equip
recordings. Its simplified rig and Constellation shell are offline evidence;
live masks, blending and Wwise routing are not reproduced. Final in-game mix
acceptance remains open. See `docs/archive/HELMET_AUDIO_COMPARISON.md`.
The correction passed 163 core tests and the 15-node generator check. After the
game closed, the F15/F38 scene document was deployed with a backup, the shared
runner lock and a matching installed hash. The recordings remain unchanged;
fresh in-game listening is still pending. The deployment receipt is beside the
timing measurements.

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
