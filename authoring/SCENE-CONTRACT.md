# Helmet scene contract

The source of truth is `dist/OSF/SuitProtocol/suitprotocol.osf.json`, the six
`.af` clips, the shared grip library, and the handoff/stow profile. The retired route export, overlay,
manifest, generated sidecars, and Studio generator are no longer build inputs.
IDs retain `suitprotocol.route.helmet.` solely for stable scene lookup.

| Scene suffix | Stage sequence |
|---|---|
| stowed_to_head | stowed_to_head (single continuous clip; no waist stop) |
| head_to_stowed | head_to_held -> hold (one 90-frame loop) -> held_to_stow |
| held_to_head | held_to_head |
| head_to_held | head_to_held -> hold (one 90-frame loop) -> held_to_stow |
| hold | stow_to_held -> hold (one 90-frame loop) -> held_to_stow |

Two variants add Heller equip from stowed and held. Two Constellation removal
aliases use the shared `helmet_head_to_held.af` for the first stage and
hand off at F63. `build_variation_scenes.py` derives all four variants from
the base scenes. Regenerate after editing a shared base cue. Heller seats at F73 and destroys the
prop at F75, with hair fade-out at F64. All held pauses use the original hold,
and held reversals enter the selected equip directly. All attach stages repeat
the appearance-fit cue. See [motion variations](../docs/MOTION_VARIATIONS.md).

OSF owns the scene prop on `R_AnimObject1`. Suit owns the real helmet's render-only
actor value and persistent `C_Hips` clone. Neither unequips armor. Scenes preserve
input/camera and use in-place playback at 1.0x speed.

| Clip / frame | Action and protocol cue |
|---|---|
| head_to_held F0 | Start full-timeline foley; hand contact at F55, release at F63 |
| head_to_held F63 | Attach hand prop, hide worn helmet, commit unsealed |
| hold F0 | Attach/reuse prop; hold.enter marks direct-to-head reversal window |
| held_to_stow F0 | `suitprotocol.audio.stow` (player-only) starts stow foley; internal carabiner latch peak at F16 |
| held_to_stow F0 | hold.exit closes that reversal window |
| held_to_stow F16 | stow.handoff captures live 2-link pose + angular velocity and launches C1 1g gravity catch |
| held_to_stow F17 | Destroy hand prop after moving 1-frame overlap |
| stow_to_held F0 | `suitprotocol.audio.unstow` (player-only) starts pickup foley; soft grab tick at F11, carabiner unclip peak at F21 |
| stow_to_held F11 | Attach hand prop, stow.suspend hides hip clone while carabiner tracks helmet pull |
| stow_to_held F21 | tether.unclip detaches strap in motion and launches empty carabiner spring-back |
| stowed_to_head F0 | `suitprotocol.audio.unstow` (player-only); F11 grab/suspend, F21 tether.unclip, F32 seal audio, F42 C1 splice into Lin F25 (+17), F79 hair fade-out, F88 show_head/commit, F90 prop destroy, F91 settled |
| stowed_to_head_heller F0 | Same F0/F11/F21 carabiner pickup, F42 C1 splice into Heller F33 (+9), F47 Heller seal audio, F73 hair fade-out, F82 show_head/commit, F84 prop destroy, F85 settled |
| stowed_to_head_tucked / _heller_tucked | F0 `suitprotocol.audio.unstow_tucked`, F15 tucked hip grab/suspend, F37 C1 splice into Lin F25 (+12, seat F83) or Heller F33 (+4, seat F77) |
| held_to_head F0-12 | Hold Lin's first pose while OSF blends from the live pickup/held pose |
| held_to_head F15 | Start Lin's actor-positioned helmet-equip event |
| held_to_head F71 | Reveal worn helmet and commit sealed; recording contact peak lands here |
| held_to_head F73 | Destroy hand prop after the two-frame fitted overlap |

Pickup F15 and release F16 now meet the same tucked hip placement. The release
clone inherits the actual scene prop pose, then settles only the remaining live
torso difference. See [hip placement](../docs/archive/HELMET_HIP_PLACEMENT.md) for the
authoring inputs, profile values and pending visual acceptance.

Equip uses the accepted Lin MQ101 crop (source F2958-3110), with 12 leading
frames added for OSF's registered-scene 0.4-second crossfade. The entire lift
and adjustment then play at original speed, for 165 frames / 5.467 seconds.
The same clip serves pickup-to-head and direct held-to-head. The first pose
stays stationary during the crossfade so it does not consume the initial lift.
The engine blends the displayed outgoing right arm/carrier and introduces the
left arm from the live pose. This uses the existing registered-scene blend;
`blendIn` is not a supported scene JSON override. No new stages or runtime
policies are needed. See `history/integrate_lin_equip.py` and `build/lin-equip/` evidence.

Removal is based on the accepted trimmed, reversed Lin preview.
Its 141 frames / 4.667 seconds include a 12-frame entry pose, original-speed
reverse reach (fitted crop F140-120), an eight-frame blend across the chin
adjustment to F82, reverse lift/lowering (F82-0), and an 18-frame blend into the
previous held endpoint. Both removal paths use the same contact clip and cues,
then the existing hold/stow stages. See `history/prepare_lin_removal_preview.py` and
`build/lin-removal/`; the original endpoint is frozen under
`local/lin-removal-preview/original_removal_endpoint.af` for reproduction.

Both contact clips then receive the clearance pass from
`refine_helmet_clearance.py`: up to 8 cm additional lift, 1.5 cm forward offset,
and 18 degrees of pitch that lifts the rear rim away from the scalp. The curve
eases to zero at the seated handoff. Six arm rotation tracks solve both wrists
to follow the shell without changing bone lengths or the source hand grips;
carrier, fingers, head/body, duration, pickup, hold, and stow remain intact.
See `docs/archive/HELMET_CLEARANCE.md` for derivation, numeric checks, and visual limits.

Head-contact and belt-carabiner stow/unstow clips use `upperBody`;
`helmet_hold.af` uses `rightArm`. Animation's old `contactPose` override is gone;
this candidate plays the authored upper-body pose during head contact and
hip stow/unstow. Do not restore unsupported fields to the JSON.

Scalp hair uses render opacity around helmet contact. The 2026-10-20 decision
retires the Hat/HideEar compression experiment. No temporary scalp culling or
fitted hood reveal is armed (hair.hide/hair.release remain unused).
Both variants of each contact clip carry:

- equip (`helmet_held_to_head.af`): `suitprotocol.hair.fade_out` at F62, a 0.30 s
  ease to invisible at the F71 seat. The scene's completion restores opacity
  only after the native helmet has hidden the hair (bounded 1 s wait, then a
  normal fade-in).
- removal (`helmet_head_to_held.af`): `suitprotocol.hair.fade_hidden` at F62
  (instant, while the worn helmet still hides the hair), then
  `suitprotocol.hair.fade_in` at F63, a 0.45 s ease back to opaque. It follows
  `helmet.hide_head` and `transition.commit` at the same frame, so the fade
  begins with the helmet-off handoff.

The first timing refinement moves equip three frames later (F59 -> F62) and
removal three frames earlier (F67 -> F64), or 0.10 s at the clips' 30 fps.
The follow-up moves removal one more frame earlier (F64 -> F63), starting
immediately after the worn helmet hides rather than waiting another frame.

Interruption, reconciliation and completion restore opacity. Loading resets
the fade and releases its private renderer Model. The retired compression and
relaxation cues are absent from the shipped scenes and ignored by the runtime.
The old morph and bone-scale request-file probes remain diagnostic-only.

The opacity mechanism (a private renderer Model, re-keyed and
re-registered scalp geometry) is described in `docs/DEVELOPMENT.md`
and the OSF RE module `rendering.hair_model_fade`. Live captures validated male
short hair and female dreadlocks and Viking braids; modded hair is matched by
the same head-part model stems but was not visually tested.

The pinned clearance generator reproduces the older hood-window scene JSON.
Use its AF output for geometry reproduction; retain the current dist scene
document, which carries the hair fade cues above.

Both Lin contact clips use the Constellation shell's `C_Head` skin binding fit.
See `docs/archive/HELMET_CONTACT_ALIGNMENT.md` for its original derivation and the older
removal clip. Lin's native `AnimObjectA` trajectory is fitted and rebased onto
`R_AnimObject1`; removal follows the fitted head through F63, while equip follows
it from F71 through prop destruction. Seated residual is below 0.22 mm / 0.009
degrees. Both head and carrier descend from the fully weighted
chest, preserving their fitted relationship under the upperBody spine seam.
The prop still comes from the equipped helmet; Constellation remains the tested
fit target. The preview's actual equip actions, fixed helmet, holds, camera and
control lock are not part of these normal scenes.

Verified ground/worn model pairs use the same base and variant scenes. At each
`suitprotocol.helmet.apply_appearance` cue, the native runtime writes
`inverse(Constellation headFromGround) * model headFromGround` from identity,
including when OSF reattaches the same prop. Attachments must retain the default
`R_AnimObject1` node and identity transform; inline overrides are rejected by the
contract tests. Materials are applied only once per distinct clone. The native
hip clone composes the same correction after inherited handoff/stow placement.
Explicit per-form hip placements retain their final user-authored coordinates.
See `docs/HELMET_MODEL_ALIGNMENT.md`. Base scene edits require regenerating the
variant scenes; regenerate the native fit table only when measurements change.

At the same mark, Animation dispatches actions before cues. Tests inspect this
document and replay its cues against Protocol; they do not render models. A
successful start does not prove prop creation or a seamless transform. Run live
acceptance after changing masks, clips, or cue frames.

## Animation 2.0 content

The shipped file uses schema 2. Each timed segment is a global node; automatic
`end` edges connect the segments within a helmet route. Existing route IDs are
the entry node IDs, and continuation IDs append `/segment-N`. Actions, cues and
sounds belong to their node, preserving the original frame marks and masks.
`scene_routes.py` lets authoring tools edit complete routes while emitting this
node format. Runtime policy keeps apparel and held items, leaves player input
and the camera alone, revokes scene controls, and follows the moving actor.
