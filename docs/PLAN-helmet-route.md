# Manual helmet revival plan

Updated 2026-10-16. Supersedes the August M1/M2/M3 route-runtime plan.
The goal remains an equipped helmet that moves convincingly between head, hand,
and hip. The supported OSF scene API is the current mechanism.

## Milestone 1: vanilla Constellation helmet

- [x] Pin current Animation and OSF Settings native headers.
- [x] Remove Overlay, OSF UI bridge, Studio preview, and route-generation integrations.
- [x] Ship one five-scene document and native Settings schema with Manual defaults.
- [x] Preserve visibility swaps, finite held dwell, hip handoff, and countermand.
- [x] Refuse failed unseals and discard old scene handles on world reset.
- [x] Build native code and pass core tests, including the shipped manual cycle.

Fresh in-game acceptance in a breathable area, third person, weapon holstered,
Manual mode, and vanilla automatic helmet hiding off:

- [ ] Settings loads the schema, saves a binding, and dispatches once per press.
- [ ] Three complete head -> hand -> pause -> hip -> hand -> head cycles without lost or duplicate helmets.
- [ ] Inspect head swaps F25 off/F56 on, prop cleanup F58, hip swap F16, and hip settle.
- [ ] Countermand before head swap, during held pause, and while stowing; each resolves correctly.
- [ ] Repeat looking up/down/sideways and on both player body rigs.
- [ ] Menu, weapon draw, and another OSF scene interrupt safely and leave the toggle usable.
- [ ] Save/load mid-cycle, reload another save, and quit cleanly; no stale callbacks affect the new world.
- [ ] Protocol diagnostics show no active/pending scene at endpoints; helmet diagnostics show a valid clone.

The milestone is accepted after these live checks. Build/test/deployment success
alone does not establish geometry or animation feel.

## Milestone 2: Automatic mode

- [x] Automatic (`follow_game`) is the schema and C++ default; Manual stays selectable.
- [x] Vanilla's hide-helmet actor value flip triggers the removal and the equip.
- [x] The DESIGN.md deferral list, a bounded timeout, and a silent instant fallback.
- [x] Manual override, countermand, failure, and world-reset paths stay the floor.
- [x] Native build and all 94 core test groups pass.

In-game acceptance: deploy with Starfield closed. Use Automatic mode with
vanilla automatic helmet hiding on, the Constellation helmet, third person, and
the weapon holstered. Read `[Policy]` and `[Automatic]` lines in the SFSE log.

Arrival beat:

- [ ] **Ship ramp onto a breathable planet**, walking: the helmet stays on through
  the load. On the exterior side, the removal plays while you keep walking and
  ends on the hip. Expect `[Policy] vanilla decided UNSEALED` and no `used the
  vanilla instant swap` line.
- [ ] The same exit while sprinting: the log shows `waiting for a clean moment:
  SPRINTING`. The removal plays once you walk, or after 5 s the helmet
  disappears instantly. No partial helmet.
- [ ] **Building entry from an exposed exterior** (airless world, pressurized
  interior): helmet on outside; the removal plays inside after the door.
- [ ] Leaving again for vacuum: the equip plays on the exposed side and ends
  sealed. Automatic mode does not use the critical instant seal here.
- [ ] Turning straight back through the door during the wait: each side ends
  where vanilla puts it. No helmet off in vacuum, none stuck on indoors.
- [ ] No fight with vanilla: no flicker while the old state is held, and at
  most one `vanilla reasserted` line per decision.

Deferrals and overrides:

- [ ] Weapon drawn on arrival waits (`WEAPON_DRAWN`) and plays after holstering.
  Dialogue started at once shows no motion inside it. Combat waits for the
  4 s post-combat calm.
- [ ] Furniture, another OSF scene, and the jetpack each defer. Any non-Constellation
  helmet without a profile swaps instantly (`NO_FITTED_PROFILE`).
- [ ] The toggle mid-removal countermands it. A helmet toggled on stays on in
  that area and follows vanilla again after the next area change.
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

## Later work

The ordered roadmap is in [DESIGN.md](DESIGN.md): automatic mode as the default,
the arrival beat, first-person audio and visor, companions, then anticipatory
sealing. Supporting work: validate decompression, ship boundaries, and combat
deferral; expand helmet profiles; add ARMA loading for demonstrated clone
failures; preserve flashlight intent; test first-person skeleton playback. A new editor integration or replacement route
runtime is not required. Existing authoring helpers remain historical references.
