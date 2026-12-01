# Trailer capture session plan

Drafted 2026-10-22. Turns the shot list in [MARKETING.md](MARKETING.md) into a
session you can execute. The beats, order and craft rules live there; this page
is the shoot.

Read this with [ACCEPTANCE.md](../../docs/ACCEPTANCE.md) open. Its last presentation
bullet — natural walking and controller use, hotkey dispatch, camera framing,
continuous rendered motion and audio, none of which scripted positions or native
readback can close — is precisely what this session exercises. **Treat the first
session as a test shoot that produces acceptance findings, and the trailer as
its by-product.** Plan on a second session for the real takes.

## Do not use the test harness for this

The scenario runners in [test/game](../../test/game/README.md) capture WGC stills on
a minimum spacing, not video, and they drive the game through the console mailbox
rather than physical input. They cannot produce footage, and the QASmoke fixture
they pin is a debug room. Everything below is a normal play session with a
recorder running.

## Before the session

**Build and deploy the production payload.**

```bash
xmake f -y -c -m releasedbg -o build/revival
xmake build -y 'Suit Protocol'
xmake build -y suit-protocol-test
xmake run suit-protocol-test
```

Then deploy with Starfield closed. Confirm `suit_test_hooks=false`; the deploy
target rejects test builds. Record the deployed DLL and payload hashes in the
run notes — footage captured against an unrecorded binary is not acceptance
evidence.

**Use the normal MO2 profile**, not `Suit Protocol Arrival Testing` and not any
`-CockpitCandidate` / `-AirlockCandidate` helper profile. No test Papyrus helper
staged.

**Settings (OSF Settings > Suit Protocol).**

| Control | Value | Why |
|---|---|---|
| Helmet control | Automatic for the arrival/departure beats, Manual for the held and dialogue beats | Automatic is the shipped behaviour and the point of beats 2–4; Manual gives a three-second held pause you can shoot to |
| Animate companion | On | Beat 5 |
| Show helmet on hip | On | The signature silhouette |
| Toggle helmet | **bind it** | Unbound by default; needed for every Manual take |
| Hold helmet briefly | **bind it** | The hip → hand → pause → hip gesture for the beauty shots |

Back up `Documents/My Games/Starfield/ControlMap_Custom.txt` before binding, and
verify its SHA-256 on restore. The settings runner does this for a reason.

**Keep vanilla automatic helmet hiding enabled.** Automatic mode observes that
preference; with it off, beats 2–4 have no trigger.

**Wear a measured helmet.** Constellation, Cydonia (use it for at least one take
— it is the material variant) or Deimos. **Mark I and approximate fits are
excluded from the fit table and will take the vanilla instant swap**, so a take
with the wrong helmet silently produces no animation at all. Verify before
rolling:

```text
cgf "SuitProtocolNative.DebugDumpHelmet"
cgf "SuitProtocolNative.DebugDumpProtocol"
```

Close the console afterwards — queued gameplay work does not run while it is
open. Logs land in `Documents/My Games/Starfield/SFSE/Logs`.

**Graphics.** Highest settings you can hold a stable framerate at. Then
specifically:

- **Motion blur off.** It smears the helmet through the fastest part of the arc,
  which is the frame a skeptic screenshots.
- Depth of field and film grain off. Clarity over mood; the colour grade belongs
  in the edit.
- Fixed resolution scaling, no dynamic scaling, no frame generation.

**Audio.** Set the in-game **music slider to zero** and leave ambience, effects
and dialogue up. You want a clean ambience and SFX bed so the editor can place
music under it and leave the seal sitting in the clear, per the craft rules. For
the seal and release themselves, the editor should layer
`authoring/local/sound-candidates/seal.wav` and `unseal.wav` directly (local,
not part of the payload) —
you own those files, and a clean copy mixes louder than the in-game instance.

**Recorder.** OBS or ShadowPlay, 2160p or 1440p, 60 fps, 50 Mbps or better,
NVENC. Record system audio only, no mic. Start recording before the take begins
and stop after the motion fully settles — never trim into the motion on the
recorder.

## Camera and HUD

The idle vanity orbit is the main enemy of a clean take, and their own survey
notes `[Camera] bDisableAutoVanityMode=1` in the INI did not suppress it
reliably. Use the method that worked:

```text
cgf "Utility.SetINIBool" "bDisableAutoVanityMode:Camera" true
cgf "Game.ForceThirdPerson"
```

Then establish the camera, wait a second, and issue **`tfc` once, unfrozen**.

**Never use `tfc 1`.** It freezes gameplay, so the animation will not play. This
is the single easiest way to waste a session.

Other setup:

- `tm` to hide the HUD. Re-enable it to change settings, then hide it again.
- `fov <n>` for a consistent focal length across the whole shoot; write the value
  in the run notes so session two matches.
- `sucsm <n>` for free-camera speed on the beauty shots.
- `tdetect` so NPCs stop reacting to you, and `tcai` if a crowd keeps walking
  through frame. Leave both off for the Lodge dialogue beat — you need Sarah
  behaving normally.
- Pin the time of day if `set GameHour to <n>` works in your build, so exterior
  takes match. Otherwise shoot all exterior beats in one sitting.

## On-set discipline

Automatic motion defers in every one of these states, and Manual inherits the
same floor. While a take is rolling:

- **Holster.** A drawn weapon blocks motion outright.
- **Walk.** No sprinting, no jumping, no jetpack, no swimming.
- No menus, no console, no dialogue (except the beat that is dialogue), not
  seated, not in furniture.
- Out of combat, and at least four seconds past the last shot fired.

Timings worth having in your head while you shoot:

| Interval | Length | What it means on set |
|---|---|---|
| Animation wait | 5 s | If no clean moment arrives, you get the instant swap and the take is dead |
| Manual held pause | 3 s | Your window to start dialogue or frame the held pose |
| Automatic breathable dwell | 0.6 s | Automatic removal reaches the hip quickly; do not expect a long held beat from it |
| Settle after an animated change | 2 s | Policy will not reverse a just-animated state inside this |
| Transition cooldown | 0.25 s | Do not mash the toggle between takes |
| Companion stagger | 2 s | Sarah follows you by two seconds on shared breathable motions |

## Capture save set

Make a hard save at each of these and keep them for session two. Reload between
takes so conditions are identical.

| Save | Where | Beats |
|---|---|---|
| `TRAILER-01-cydonia-in` | Cydonia interior, a few metres back from exit door `002B3BC7`, Sarah following | 1, and the coda A/B |
| `TRAILER-02-cydonia-out` | Mars exterior just outside that door | 2, 3 |
| `TRAILER-03-cydonia-return` | Mars exterior, a few metres back from entry door `002DC7E0` | 4 |
| `TRAILER-04-lodge` | The Lodge interior, Sarah following, both unsealed | 5 |
| `TRAILER-05-atlantis` | New Atlantis plaza, helmet stowed on hip | 6 |

Cydonia carries beats 1–4 by itself: a breathable domed interior against an
airless red exterior, with both load doors already identified from the departure
and door-reversal fixtures. It is the best-looking and best-proven location in
the project for this.

Sarah is reference `00005986` and her measured NPC Constellation helmet is
`00104632`, if you need to confirm or restore her loadout.

## Take-by-take checklist

Shoot in this order. It is not the trailer's order — it front-loads the hardest
beats while you are fresh and the light is consistent.

### Take group A — beat 1, the seal (save 01, **Manual**)

Walk toward door `002B3BC7`, holstered. Press Toggle helmet mid-stride and keep
walking through the hip → hand → head motion. Do not stop.

- [ ] Motion completes without a stop, stutter or snap
- [ ] Both hands follow the shell through the raise and tilt
- [ ] **Rear-view clearance** — repeat this take with the camera behind and
      slightly above. This is an open acceptance item, so capture it even if the
      front-facing take is good
- [ ] Scalp hair fades out as the helmet seats, with no poke-through at any point
- [ ] The seal lands as one clean sound
- [ ] 3+ usable takes

### Take group B — beats 2 and 3, out and vacuum (saves 01 → 02, **Automatic**)

Activate the door sealed, step out, then walk a loop of the exterior. Pure
coverage; no mod motion to catch here.

- [ ] Light transition is clean through the door fade
- [ ] Exterior ambience is present and music is at zero
- [ ] 2–3 walking shots, one wide, one tight

### Take group C — beat 4, home (save 03, **Automatic**)

The money beat. Approach `002DC7E0`, activate, keep walking on the far side and
let Automatic remove the helmet while you move.

- [ ] Removal starts while walking and does not interrupt the walk
- [ ] It is the animation, **not** the instant fallback — confirm in the log
      after each take; a fallback take looks nearly right and is useless
- [ ] Helmet reaches the hand, then the hip, in one continuous unbroken shot
- [ ] Hair fades back in cleanly
- [ ] **Hip placement** against the rear-right belt reads correctly from behind
      and from three-quarter rear — another open acceptance item
- [ ] 5+ takes. This is the one you will reshoot most

### Take group D — beat 5, the dialogue two-shot (save 04, **Manual**)

Press Toggle helmet, then activate Sarah inside the three-second held pause. The
held pose persists through the whole conversation once dialogue is open.

- [ ] Player holds the helmet through the full conversation
- [ ] The pose does not pop or re-seat when the dialogue camera takes over
- [ ] Sarah's own helmet is visible, on her hip or in her hands
- [ ] Framing holds both actors and both helmets
- [ ] 5+ takes

**Expect this one to be expensive.** Getting *both* actors holding their helmets
at once means catching the two-second companion stagger during an automatic
indoor arrival, and dialogue does not start new motion — only an already-held
pose survives into it. Shoot the reliable version first (you holding, Sarah's on
her hip), then spend a block of takes chasing the both-holding frame. If it does
not come, the reliable version is still the strongest image in the trailer.

### Take group E — beat 6, signature shots (saves 04, 05)

- [ ] Hip helmet from behind, walking through the New Atlantis crowd
- [ ] Hold helmet briefly at a console or window, shot with free camera
- [ ] A photo-mode hold
- [ ] Hip silhouette against the Mars exterior, if the light is still matching

### Take group F — the coda A/B (save 01)

Capture the vanilla side from the **same save at the same door with the same
helmet**, in a second MO2 profile that does not load the plugin. Match the
camera position and FOV exactly; the A/B only works if the only difference is
the mod.

- [ ] Vanilla: the helmet pops on, instantly, silently
- [ ] Mod: the motion, same camera, same framing
- [ ] Both long enough to hold a half-beat past the change

Equipping an unsupported helmet (Mark I) also produces the vanilla instant swap
with the mod installed, which is a fast way to sanity-check the A-side — but it
changes the helmet on screen, so do not cut the comparison from it.

## Reject a take if

- Any cut-worthy frame is missing, because the motion did not complete
- The instant fallback fired instead of the animation
- The vanity camera drifted or an idle orbit started
- The helmet clips the body, the suit or the hair at any angle
- You sprinted, jumped, drew a weapon or opened a menu inside the take
- The HUD is visible in a frame you intend to use

The no-cut rule in the craft notes means a take with one bad frame costs the
whole beat. Reshoot rather than planning to cut around it.

## Log per take

So the session doubles as acceptance evidence rather than needing a second run:

- Take ID, beat, save, mode, helmet form and fit ID
- Pass or fail against the boxes above, and which box failed
- Whether the animation or the fallback ran, read from the log
- Angles captured, for the three open visual items (rear-view clearance, hip
  placement, all-angle hair clearance)
- The deployed DLL and payload hashes, once, at the top

Any failure here is a real acceptance finding. Write it into the relevant topic
document — [HELMET_CLEARANCE.md](../../docs/archive/HELMET_CLEARANCE.md),
[HELMET_HIP_PLACEMENT.md](../../docs/archive/HELMET_HIP_PLACEMENT.md),
[MOTION_VALIDATION.md](../../docs/archive/MOTION_VALIDATION.md) — rather than only into the edit
notes, because a problem the camera finds is a problem a player will find.

## After the session

1. Restore `ControlMap_Custom.txt` from the backup, with the game closed, and
   verify its hash.
2. Re-enable the HUD and reset any INI or console state you changed.
3. Log the outcome against the acceptance checklist, including which open visual
   items the footage now covers and which it does not.
4. Hand the usable takes to the edit with the shot list and its craft rules. The
   editor needs the no-cut rule, the one-second music drop at beat 4, and the
   rule that nothing the mod does not ship gets mixed in — no helmet muffle, no
   visor overlay, no breath, no camera dip.
