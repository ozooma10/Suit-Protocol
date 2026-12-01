# Rotation snap diagnostic — 2026-10-22

**Status: resolved.** The continuity fix is merged into OSF Animation, Suit
Protocol moved to Animation 2.0, and the user confirmed on 2026-10-23 that the
snap is gone in manual play.

## Symptom

Running forward and tapping move-left while the helmet was being lifted from or
returned to the head snapped the upper body. The one-handed hold did not.

## Cause

All 18 captured jumps originated at `c_spine`, weighted at 0.25 in the
upper-body mask. Each time, the live and authored quaternions crossed 180
degrees of separation (their dot product changed sign), and `Nlerp` re-chose the
shortest arc on every call. A 2.4-degree input change could become a
75.9-degree output jump and return on the next sample. Base-pose capture was
fresh throughout; this was not a stale-base or probe-gate failure.

## Fix

OSF Animation keeps continuous quaternion representatives for the live and
authored endpoints per skeleton joint, so the interpolation arc survives the
half-turn boundary. Mask weights, translations, clips and cache capture are
unchanged; additive blending is untouched. On the captured trace this removed
all jumps above 8 degrees (from 18) and cut the largest consecutive chest
rotation from 77.24 to 4.16 degrees. Captured samples 121–123 remain a native
regression fixture in the Animation suite.

## History

The pose-trace capture hooks, replay harness, deploy/restore scripts and
analysis tool were removed once the fix was accepted. They remain in Git at
`e902452` (`diagnostics/rotation-snap-20261022/`, `tools/Analyze-PoseTrace.py`).
