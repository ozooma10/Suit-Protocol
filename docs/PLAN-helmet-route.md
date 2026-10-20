# Manual helmet revival plan

Updated 2026-10-20. Supersedes the August M1/M2/M3 route-runtime plan.
The goal remains an equipped helmet that moves convincingly between head, hand,
and hip. The supported OSF scene API is the current mechanism.

## Milestone 1: vanilla Constellation helmet

- [x] Pin current Animation and OSF Settings native headers.
- [x] Remove Overlay, OSF UI bridge, Studio preview, and route-generation integrations.
- [x] Ship one five-scene document and native Settings schema (Automatic is now the default).
- [x] Preserve visibility swaps, finite held dwell, hip handoff, and countermand.
- [x] Refuse failed unseals and discard old scene handles on world reset.
- [x] Build native code and pass core tests, including the shipped manual cycle.

Fresh in-game acceptance in a breathable area, third person, weapon holstered,
Manual mode, and vanilla automatic helmet hiding off:

- [ ] Settings loads the schema, saves a binding, and dispatches once per press.
- [x] Three complete head -> hand -> pause -> hip -> hand -> head cycles without lost or duplicate helmets. Passed in the 2026-10-16 QASmoke performance/lifecycle run; fine motion quality remains separate.
- [ ] Inspect current Lin head swaps F63 off/F71 on, equip prop cleanup F73, hip swap F16, and hip settle. The 2026-10-20 decision uses hair fading only, retiring the Hat/HideEar morph hooks and cues; no temporary hood. Earlier male/female contact bursts were inspected, but all-angle clearance and motion acceptance remain open.
- [ ] Countermand before head swap, during held pause, and while stowing; each resolves correctly.
- [ ] Repeat looking up/down/sideways and on both player body rigs.
- [ ] Menu, weapon draw, and another OSF scene interrupt safely and leave the toggle usable.
- [ ] Save/load mid-cycle, reload another save, and quit cleanly; no stale callbacks affect the new world.
- [ ] Protocol diagnostics show no active/pending scene at endpoints; helmet diagnostics show a valid clone.

The milestone is accepted after these live checks. Build/test/deployment success
alone does not establish geometry or animation feel.

The retired 2026-10-17 compression candidate additionally passed background face-data
replacement, active interruption, save/load during compression, a fresh post-load
cycle, clean endpoints and normal quit. This covers those targeted lifecycle
paths; it does not close the broader interactive checklist. See
[historical compression evidence](IMPLEMENTATION_STATUS.md#native-hair-compression-plus-fade-2026-10-17-retired).

The 2026-10-16 performance/lifecycle run passed a quickload 1.589 seconds into
equip and restoration of separate sealed/stowed saves. Those cases cover part
of the combined lifecycle item above; graceful quit and active hair/hood-window
interruption are still separate checks. Evidence:
`../build/live-performance/performance-results.json` and
[the current status](IMPLEMENTATION_STATUS.md#live-performance-and-lifecycle-check-2026-10-16-1757-1812-edt).

## Milestone 2: Automatic mode

- [x] Automatic (`follow_game`) is the schema and C++ default; Manual stays selectable.
- [x] Vanilla's hiding preference plus environment conditions trigger removal/equip independently of cosmetic overrides.
- [x] The DESIGN.md deferral list, a bounded timeout, and a silent instant fallback.
- [x] Manual override, countermand, failure, and world-reset paths stay the floor.
- [x] Native build and all 101 current core test groups pass, including preference ownership/save restoration, saves between cosmetic writes, natural-policy round trips, default-timeout door reversal, and hair fading/cleanup.

In-game acceptance: deploy with Starfield closed. Use Automatic mode with
vanilla automatic helmet hiding on, the Constellation helmet, third person, and
the weapon holstered. Read `[Policy]` and `[Automatic]` lines in the SFSE log.

Acceptance scope for this follow-up: background commands and captures only,
as requested. Natural cell/atmosphere transitions can establish policy and
lifecycle behavior. They do not establish walking/sprinting input or motion
quality during locomotion; those portions remain unchecked until an interactive
playtest. The earlier QASmoke actor-value injections do not count as natural
arrival/exit evidence.

Arrival beat:

- [ ] **Ship ramp onto a breathable planet**, walking: the helmet stays on through
  the load. On the exterior side, the removal plays while you keep walking and
  ends on the hip. Expect `[Policy] vanilla decided UNSEALED` and no `used the
  vanilla instant swap` line.
- [ ] The same exit while sprinting: the log shows `waiting for a clean moment:
  SPRINTING`. The removal plays once you walk, or after 5 s the helmet
  disappears instantly. No partial helmet.
- [x] **Building entry from an exposed exterior** (airless world, pressurized
  interior): helmet on outside; the removal plays inside after the door.
  Passed twice through Cydonia's actual door in the 2026-10-16 background run,
  with the player stationary after loading.
- [x] Leaving again for vacuum: the equip plays on the exposed side and ends
  sealed. Automatic mode does not use the critical instant seal here. Passed
  twice at Cydonia; the second exit capture shows the helmet in hand before
  the head cue, with `forceHide=true` and the hiding preference still enabled.
- [x] Turning back through the actual Cydonia door while removal is still pending
  cancels it; the helmet stays sealed outside, holstering starts no stale scene,
  and re-entry removes it normally. Passed with a **20 s private test wait** on
  2026-10-17, with zero instant fallbacks; the default-wait pass below supersedes
  that conditional result.
- [x] Default **5 s** Cydonia turn-back keeps the helmet on throughout. The
  load-door activation holds removal through the 10.007 s departure, then the
  destination cancels it with zero fallbacks. Fresh run
  `20261017-061344-827-SuitProtocolArrival` passed all nine assertions, including
  holster/late-scene checks and normal re-entry. Exterior/interior captures inspected.
- [ ] No fight with vanilla: no flicker while the old state is held, and at
  most one `vanilla reasserted` line per decision.

The background run passed the log portion of the last item (zero reassertions
on each exit, one on each entry), with no instant fallbacks. Still captures do
not establish continuous freedom from flicker, so the combined item stays open.
The default-wait door-return fix closes the behavioral timing gap; still captures
and log assertions do not establish continuous freedom from flicker.

- [x] Save while a manual indoor seal owns the temporary preference override,
  then load it during a removal: the saved `SUIT/HELM` record restores ownership,
  Automatic mode restores the original hiding preference, and removal finishes
  with no active/pending scene or retained hair/hood suppression.

Evidence: [arrival results](IMPLEMENTATION_STATUS.md#arrival-acceptance-follow-up-2026-10-16)
and `../build/arrival-acceptance/artifacts/20261017-013603-900-SuitProtocolArrival/acceptance-results.json`.
That run used DLL `43AC9EBFE4CEBE6C8D3A1E78A9F59A97785F1090DD4D7C33928E8504B84245EB`.
The disposable game was stopped by the harness; graceful game quit remains untested.

Deferrals and overrides:

- [x] A drawn Eon defers automatic removal (`WEAPON_DRAWN`); holstering resumes
  animated removal. Keeping it drawn reaches one instant fallback after 5.008 s,
  with no late scene after holstering. Passed with background preference changes
  in QASmoke on 2026-10-17; the native weapon-state check was fixed during testing.
- [x] A natural Cydonia arrival with the Eon drawn reports `WEAPON_DRAWN` and
  pending removal with no active scene. Passed with both 5 s and 20 s waits.
- [ ] Dialogue started at once shows no motion inside it. Combat waits for the
  4 s post-combat calm.
- [x] Another active OSF scene defers equip (`EXTERNAL_SCENE`); ending that scene
  resumes equip and reaches a sealed endpoint without an additional fallback.
- [ ] Furniture and the jetpack each defer.
- [x] A UC pilot helmet without a fitted profile seals and unseals instantly
  (`NO_FITTED_PROFILE`), with no active/pending scene at either endpoint.
- [x] Calling the manual toggle after the head-removal cue countermands and
  reseals. It stays sealed against the unchanged indoor policy; a real cell
  change to Cydonia clears the override and completes removal. This covers the
  native toggle path, not physical hotkey dispatch or every countermand phase.
- [ ] `DebugDumpProtocol` at rest with a pending change reports `deferral=NONE`
  (no false swimming or scripted-scene bits). Record walking, running,
  sprinting, and jetpack speeds to calibrate the 6.5 m/s and 2.5 m/s thresholds.
- [ ] Equip and unequip the helmet and a weapon together (inventory, or
  OSF Defeat recovery) repeatedly: no crash. At most one `hide-helmet value
  cache was being rebuilt` warning per session, and the log reports
  `guarded hide-value read verified` once.
- [ ] Upgrade: a saved Manual selection stays Manual, and an unsaved one becomes
  Automatic. The menu shows **Wait for a clean moment** and **Post-combat calm**,
  and none of the three retired Smart toggles.

The 2026-10-17 follow-up passed 14 scoped background assertions and three inspected
captures on DLL `A3F87840A1794B4ACDBC0AF2CA0A5F7E41C98C25C8CC058EF25A8FDD3B65B6CA`,
which is deployed in MO2. Evidence:
`../build/arrival-acceptance/artifacts/20261017-040715-144-SuitProtocolArrival/deferral-results.json`
and [the deferral report](IMPLEMENTATION_STATUS.md#deferral-and-override-acceptance-2026-10-17).
The private game/launcher exited and the test-only helper was removed.
An attempted same-value preference write did not create a policy reversal;
that failed-stimulus record is retained and is separate from the actual-door
follow-up below. Walking, sprinting, ship ramps, and continuous visual
inspection remain open under the background-only testing scope.

The actual-door follow-up passed eight assertions with the isolated **20 s** wait
on the same DLL, including no late removal after waiting past that timeout.
Evidence: `../build/arrival-acceptance/artifacts/20261017-044650-456-SuitProtocolArrival/door-reversal-results.json`
and [the timing report](IMPLEMENTATION_STATUS.md#actual-door-reversal-acceptance-2026-10-17).
The default-5 s failed expectation is retained in run `20261017-044102-947`.
Original private Settings values were restored, the helper was removed, and
both owned sessions/launchers exited. Production defaults were not changed.

## Later work

The ordered roadmap is in [DESIGN.md](DESIGN.md): automatic mode as the default,
the arrival beat, first-person audio and visor, companions, then anticipatory
sealing. Supporting work: validate decompression, ship boundaries, and combat
deferral; expand helmet profiles; add ARMA loading for demonstrated clone
failures; preserve flashlight intent; test first-person skeleton playback. A new editor integration or replacement route
runtime is not required. Existing authoring helpers remain historical references.
