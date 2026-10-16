# Manual helmet revival plan

Updated 2026-10-15. Supersedes the August M1/M2/M3 route-runtime plan.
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

## Later work

The ordered roadmap is in [DESIGN.md](DESIGN.md): automatic mode as the default,
the arrival beat, first-person audio and visor, companions, then anticipatory
sealing. Supporting work: validate decompression, ship boundaries, and combat
deferral; expand helmet profiles; add ARMA loading for demonstrated clone
failures; preserve flashlight intent; test first-person skeleton playback. A new editor integration or replacement route
runtime is not required. Existing authoring helpers remain historical references.
