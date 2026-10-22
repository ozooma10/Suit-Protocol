# First-person equip/unequip effect investigation

2026-10-22. The approved pulse is now implemented. The original investigation
below is retained as provenance; current results are in
[FIRST_PERSON_VALIDATION.md](FIRST_PERSON_VALIDATION.md).

## Implemented candidate

`HelmetPulse` receives the same committed presentation edges as contact audio.
After the user could not see the original effect, equip now uses strength 0.20
over 0.35 seconds; removal uses 0.14 over 0.28 seconds. Each holds its peak for
60 ms before smoothstep decay. Duplicate state, maintenance and adopted
state produce no pulse. Suppression consumes the edge instead of replaying it
later. Reversal, reset or unavailable presentation stops the owned instance.
The rejected recurring-air scheduler and assets have been removed.

`HelmetPulseOutput` applies `PhotoMode_BlueCool_IMOD` as a separate native
instance, retains it, updates only its strength, and removes by pointer identity.
It does not edit the vanilla form or use the shared cross-fade chain. The adapter
is fenced to the proven 1.16.244 native contract and fails closed when that
contract does not match. Canonical ABI/lifetime evidence lives in OSF RE's
[`rendering.helmet_pulse`](../../OSF%20RE/tools/ghidra/context_repo/modules/rendering.helmet_pulse.json).
No CommonLib header change, ESM, overlay, camera effect or additional engine
service bump is needed. Existing contact audio already uses services 4.0.

Production build and 170 C++ tests pass. The initial private game session confirmed real
animated and instant/fallback pulses, same-form isolation and return to the
existing view. It does not establish dark/exterior readability, actual aiming
and menu interruption, or the user's acceptance of the combined action. The user
reported no visible effect in the initial normal-install test despite three
logged first-person pulses. Rendering and cleanup checks are not perceptual
acceptance; the revised tuning remains a candidate until the user tries it.

## Original recommendation and preview

The following describes the investigation before implementation, not the current
test coverage.

Prototype a **brief, faint cool-colour pulse at helmet contact**, synchronized
with the existing latch/hiss. Use the release contact and tail for removal,
with a shorter or weaker pulse. Start around image-space strength 0.04–0.08
and a total duration of 0.15–0.25 seconds, then judge the actual combined motion
and sound. These are tuning targets, not accepted settings.

The view must return completely to normal after each action. No overlay,
helmet rim, persistent tint, reflections, fog, vignette, blur, FOV change,
breathing or periodic enclosed-air clips. Remove the rejected air scheduling
from the next implementation. Retain committed-state contact routing so the
Automatic instant swap receives the same action cue; adopting/restoring an
existing state must remain silent. Suppress the visual accent when a menu,
loading, aiming or combat makes it distracting; do not delay the vanilla swap.

This is a colour accent, not visible helmet motion. The isolated preview proves
it can render; it does not prove it will make equipping feel physical. That
requires a short combined prototype and the user's perceptual acceptance.
Do not close release gate 1 on the basis of this investigation.

## Original preview test

A fresh local disposable session, `20261022-220013-243-SuitCompanion`, loaded
the validated SPCompanionSeed, then QASmoke in first person. It used the installed
baseline DLL, not a new Suit Protocol implementation. Existing console/native
commands applied and removed `PhotoMode_BlueCool_IMOD` (`Starfield.esm:001EB726`)
at strengths 0.04, 0.08 and 0.12. Native `Game.ShakeCamera` was also sampled at
strengths 0.01 and 0.025, duration 0.18 seconds.

Captured first-person frames show the cool change and restoration, without a
new border or visible blur. The measured colour intervals lasted approximately
0.47–0.58 seconds because command dispatch adds latency; a 0.2-second production
pulse has **not** been tested. A central scene sample returned from RGB
`194.163, 196.100, 194.971` during the 0.08 sample to approximately
`194.442, 194.494, 191.621`, matching the neutral baseline. This is restoration
evidence in one stationary bright room, not a readability guarantee.

The native shake visibly moves the first-person view. It is an impulse, not a
controlled downward dip, and can read as an impact or recoil. Cut it from this
recommendation: moving the view risks aim and comfort for little added clarity.
The scene's `camera: none` did not prevent these independently requested native
effects; this does not qualify simultaneous animation/camera interaction.

Evidence is under
`build/companion-acceptance/artifacts/20261022-220013-243-SuitCompanion/`:

- `180345378-transient-effects-preview.json` and its log;
- `recordings/180345378-transient-effects-preview/`: timestamped raw frames,
  `probe-marks.json`, `scene-rgb.json`, `contact-sheet.png`, and
  `cool-pulse-preview.png` (animated PNG extracted from the recording);
- the probe source is `build/first-person-investigation/Run-EffectsPreview.ps1`.

The modifier was removed before normal owned-session shutdown. The harness
cleaned the temporary profile/mods. The normal installation was not replaced.
No new DLL, ESM, Papyrus script or native offset was introduced.

## Original feasibility and limits

The installed master's 190 IMAD records were inspected read-only with xDump.
The selected record overrides the cinematic colour-grading texture with
`Effects\LUTs\Photomode_Cool.dds`; it has no authored blur/DOF curve or timed
envelope. Blink, bash/impact and several ship effects contain blur or other
stronger changes and were rejected. Names alone were not treated as proof.
The dump is `build/first-person-investigation/imad-only.txt`.

Starfield's record format uses reflected data; see the primary
[xEdit IMAD definition](https://github.com/TES5Edit/TES5Edit/blob/dev-4.1.6/Core/wbDefinitionsSF1.pas)
and [reflection decoder](https://github.com/TES5Edit/TES5Edit/blob/dev-4.1.6/Core/wbDefinitionsReflection.pas).
These describe plugin records, not executable memory layouts.

Vanilla [ImageSpaceModifier.psc](../../PapyrusSource/ImageSpaceModifier.psc)
exposes strength-controlled `Apply` and `Remove`. Its `ApplyCrossFade` replaces
the previous modifier in a shared cross-fade chain; `RemoveCrossFade` removes
whatever is on that chain. **Do not use that chain as a private helmet effect.**
Direct apply/remove worked in this fixture, but removing a shared vanilla form
could affect another caller using the same form. Repeated-Apply strength
updates, smooth private fading, and private runtime form creation are unproven.
No dedicated authored form can ship while retaining the current no-ESM package.

OSF's current camera service provides orbit/third-person mechanisms, not a
first-person dip or an owned image-space pulse. Vanilla
[Game.psc](../../PapyrusSource/Game.psc) exposes the sampled shake, but a service
version change alone does not solve effect ownership or produce a controlled nod.

Before shipping, prove a private application/cleanup path, or abandon this
vanilla-form reuse. Check interruption, rapid reversals, load/menu/POV changes,
and interference with photo-mode and other image-space effects. Then check dark
interiors, bright exteriors, moving/aiming targets and the real animated and
instant state transitions. Even a faint colour change can alter readability;
absence of an overlay does not automatically satisfy no gameplay stakes.

No C++ tests or build were rerun for this documentation-only investigation.
Earlier prototype test/build results do not qualify this unimplemented effect.
