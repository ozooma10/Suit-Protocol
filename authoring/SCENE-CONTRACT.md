# Helmet scene contract

The source of truth is `dist/OSF/SuitProtocol/suitprotocol.osf.json`, the five
`.af` clips, and the handoff/stow profile. The retired route export, overlay,
manifest, generated sidecars, and Studio generator are no longer build inputs.
IDs retain `suitprotocol.route.helmet.` solely for stable scene lookup.

| Scene suffix | Stage sequence |
|---|---|
| stowed_to_head | stow_to_held -> held_to_head |
| head_to_stowed | head_to_held -> hold (one 90-frame loop) -> held_to_stow |
| held_to_head | held_to_head |
| head_to_held | head_to_held -> hold (one 90-frame loop) -> held_to_stow |
| hold | stow_to_held -> hold (one 90-frame loop) -> held_to_stow |

OSF owns the scene prop on `R_AnimObject1`. Suit owns the real helmet's render-only
actor value and persistent `C_Hips` clone. Neither unequips armor. Scenes preserve
input/camera and use in-place playback at 1.0x speed.

| Clip / frame | Action and protocol cue |
|---|---|
| head_to_held F63 | Attach hand prop, hide worn helmet, commit unsealed |
| hold F0 | Attach/reuse prop; hold.enter marks direct-to-head reversal window |
| held_to_stow F0 | hold.exit closes that reversal window |
| held_to_stow F16 | stow.handoff starts profile overlap and settle |
| held_to_stow F17 | Destroy hand prop |
| stow_to_held F15 | Attach hand prop, stow.suspend hides hip clone |
| held_to_head F0-12 | Hold Lin's first pose while OSF blends from the live pickup/held pose |
| held_to_head F71 | Reveal worn helmet and commit sealed; play seal sound |
| held_to_head F73 | Destroy hand prop after the two-frame fitted overlap |

Equip uses the accepted Lin MQ101 crop (source F2958-3110), with 12 leading
frames added for OSF's registered-scene 0.4-second crossfade. The entire lift
and adjustment then play at original speed, for 165 frames / 5.467 seconds.
The same clip serves pickup-to-head and direct held-to-head. The first pose
stays stationary during the crossfade so it does not consume the initial lift.
The engine blends the displayed outgoing right arm/carrier and introduces the
left arm from the live pose. This uses the existing registered-scene blend;
`blendIn` is not a supported scene JSON override. No new stages or runtime
policies are needed. See `integrate_lin_equip.py` and `build/lin-equip/` evidence.

Removal is based on the accepted trimmed, reversed Lin preview.
Its 141 frames / 4.667 seconds include a 12-frame entry pose, original-speed
reverse reach (fitted crop F140-120), an eight-frame blend across the chin
adjustment to F82, reverse lift/lowering (F82-0), and an 18-frame blend into the
previous held endpoint. Both removal paths use the same contact clip and cues,
then the existing hold/stow stages. See `prepare_lin_removal_preview.py` and
`build/lin-removal/`; the original endpoint is frozen under
`local/lin-removal-preview/original_removal_endpoint.af` for reproduction.

Both contact clips then receive the clearance pass from
`refine_helmet_clearance.py`: up to 8 cm additional lift, 1.5 cm forward offset,
and 18 degrees of pitch that lifts the rear rim away from the scalp. The curve
eases to zero at the seated handoff. Six arm rotation tracks solve both wrists
to follow the shell without changing bone lengths or the source hand grips;
carrier, fingers, head/body, duration, pickup, hold, and stow remain intact.
See `docs/HELMET_CLEARANCE.md` for derivation, numeric checks, and visual limits.

Head-contact clips use `upperBody`; all others use `rightArm`. Animation's old
`contactPose` override is gone; this candidate plays the authored upper-body pose
during head contact. Do not restore unsupported fields to the JSON.

Scalp hair uses the native Hat/HideEar morphs plus render opacity around helmet contact; no temporary
scalp culling and no fitted hood reveal is armed (hair.hide/hair.release remain
unused). Both variants of each contact clip carry:

- equip (`helmet_held_to_head.af`): `suitprotocol.hair.fade_out` at F59, a 0.30 s
  ease to invisible before the F71 seat. The scene's completion restores opacity
  only after the native helmet has hidden the hair (bounded 1 s wait, then a
  normal fade-in).
- removal (`helmet_head_to_held.af`): `suitprotocol.hair.fade_hidden` at F62
  (instant, while the worn helmet still hides the hair), then
  `suitprotocol.hair.fade_in` at F67, a 0.45 s ease back to opaque.

Both equip variants also carry `hair.compress_approach` F24 (0.25 over 0.30 s)
and `hair.compress` F33 (1.0 over 0.25 s). Both removal variants carry
`hair.compress_hidden` F62 (1.0 immediately), `hair.relax_partial` F96
(0.25 over 0.30 s) and `hair.relax` F105 (0 over 0.60 s). Cue IDs include
the `suitprotocol.` prefix. The longer removal hold keeps the fringe pressed
until the front rim clears; the first F86/F96 candidate released too early.

Interruption, reconciliation and completion restore opacity and release
compression. Loading revokes compression without writing retired face data.
`HairCompression` publishes cue intent from the frame drain and applies it
after native channel recomputation under the engine's face-data lock. Native
headgear weights remain a floor; no equipment bits, facial expression channels,
or bone scales change. The old request-file probes remain diagnostic-only.

The opacity mechanism (a private renderer Model, re-keyed and
re-registered scalp geometry) is described in `docs/IMPLEMENTATION_STATUS.md`
and the OSF RE module `rendering.hair_model_fade`. Live captures validated male
short hair and female dreadlocks and Viking braids; modded hair is matched by
the same head-part model stems but was not visually tested.

The pinned clearance generator reproduces the older hood-window scene JSON.
Use its AF output for geometry reproduction; retain the current dist scene
document, which carries the hair fade cues above.

Both Lin contact clips use the Constellation shell's `C_Head` skin binding fit.
See `docs/HELMET_CONTACT_ALIGNMENT.md` for its original derivation and the older
removal clip. Lin's native `AnimObjectA` trajectory is fitted and rebased onto
`R_AnimObject1`; removal follows the fitted head through F63, while equip follows
it from F71 through prop destruction. Seated residual is below 0.22 mm / 0.009
degrees. Both head and carrier descend from the fully weighted
chest, preserving their fitted relationship under the upperBody spine seam.
The prop still comes from the equipped helmet; Constellation remains the tested
fit target. The preview's actual equip actions, fixed helmet, holds, camera and
control lock are not part of these normal scenes.

At the same mark, Animation dispatches actions before cues. Tests inspect this
document and replay its cues against Protocol; they do not render models. A
successful start does not prove prop creation or a seamless transform. Run live
acceptance after changing masks, clips, or cue frames.
