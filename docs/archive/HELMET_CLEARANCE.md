# Lin helmet clearance refinement

The accepted Lin clips seat correctly, but the 2026-10-16 rear-view screenshots
show hair intersecting the shell during transit over the crown. This candidate
adds clearance to that part of both motions while retaining the fitted handoff,
clip lengths, pickup blend, held endpoint, and interruption lifecycle.

`authoring/refine_helmet_clearance.py` reads the accepted AFs and scene document
from commit `0f6d544`, checks their AF hashes, and writes only to
`build/helmet-clearance`. Regeneration never consumes its own edited dist output.

```powershell
python authoring/refine_helmet_clearance.py --preview --mesh-converter path/to/MeshConverter.py
```

Inputs are the existing human rig, CALUMI/glb2af tools, and ground-to-head fit.
The optional mesh preview also uses the locally extracted Constellation shell
and installed Blender mesh converter (also configurable with `SUIT_MESH_CONVERTER`).
Those private inputs are not distributed. See `authoring/README.md` for the shared
native-tool and rig path overrides.

## Motion

The correction smoothly rises from zero at equip F24 to full at F42, holds
through F60, and eases to zero at F71. Its maximum is 8 cm upward, 1.5 cm forward,
and 18 degrees of pitch that raises the rear rim. Rotation uses the center of
the Constellation shell's ground-mesh bounding box. Removal uses the same curve
in reverse (`equipFrame = 134 - removalFrame`), leaving the seated removal
handoff F63 unchanged.

Both wrist targets receive exactly the same rigid correction as the helmet.
A two-bone arm solve preserves upper/forearm lengths and transports each
original elbow bend plane. Only the six upper-arm, forearm, and wrist rotation
tracks are replaced. Fingers and the helmet carrier keep their original packed
tracks, so each hand retains its source grip relative to the shell. All other
packed tracks, including the head/body and arm translations/scales, are retained.
Unreachable targets fail the build instead of stretching or sliding the hands.

## Visibility and validation

The 2026-10-17 dist candidate keeps these AFs but removes all temporary hair/hood
cues for a user-requested hair-visible playtest. The table below describes the
previous hood-window candidate and the pinned generator's output. Do not replace
the current dist scene JSON with that generated historical scene document.

| Direction | Hair hidden / hood shown | Native helmet handoff | Hair release |
|---|---|---|---|
| Removal | F62 | F63 | F69, previously F66 |
| Equip | F65, previously F68 | F71 | F71, after native reveal |

The wider contact windows keep the hood in place through the final approach or
initial lift. All handoff/action/sound marks and equip prop destruction at F73
remain unchanged. Cleanup continues through the existing native protocol.

Both AFs pass the native importer. Half-frame checks measure less than 0.61 mm /
0.103 degrees of trajectory encoding error, 0.34 mm / 0.059 degrees of grip
error, and 0.20 mm / 0.009 degrees of seated handoff error. Maximum arm reach is
97.55% of its available length. Frame counts remain 165 equip and 141 removal.
The generated report includes hashes, preserved-track checks, and cue changes.

The preview plots actual shell vertices against an approximate scalp envelope;
it is not a rendered hair collision test. Rear/side views, long hair, hand contact,
and the hood/hair swap still require the user's in-game test. Constellation is
the fitted target; these measurements do not establish fit for other helmets.
