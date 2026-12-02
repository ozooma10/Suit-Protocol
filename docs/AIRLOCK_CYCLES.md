# Vanilla airlock cycles

Automatic mode recognizes the vanilla `SQ_Airlock_Doorway_Volume` chamber and
its authored inner/outer door links. Activating the outer door while inside a
breathable chamber starts an anticipated seal when the outer door's exterior
environment is confirmed exposed. There is no extra aiming/targeting check.
Merely approaching, passing the entrance, or requesting an inbound cycle from
outside does not start this path. It is built into Automatic mode.

The adapter reads trigger occupancy and both door states. It neither replaces
vanilla scripts nor opens doors, edits the InsideActors alias, delays a cycle,
or changes equipment/stats. The normal animation/deferral/manual rules apply;
activating a fast airlock does not guarantee the animation finishes first.

`AirlockAccess` reads the same chamber snapshot natively on the frame drain,
through the engine paths behind the script's Papyrus calls (traced on 1.16.244,
shared with the departure check in `ReferenceState`):
- `GetLinkedRef` is helper 44922 on the chamber's extra-data list;
- `GetOpenState` is helper 47134;
- `IsInTrigger` is its Papyrus callback 118362, called directly with no VM.
  The VM is used only to report a None target, which never occurs;
- `IsLocked` and `IsDoorInaccessible` are as described for departures;
- `Is3DLoaded` reads the reference's loaded 3D root.

`Game.FindClosestReferenceOfTypeFromRef` is replaced by a scan of the player's
interior cell for the nearest chamber trigger (base 00046611) within 12 m,
because the script only uses it there. Every function's address and prologue
is checked at startup; a mismatch leaves the Papyrus adapter in charge. While
the native snapshot works, it completes each query on the same frame. Papyrus
is still asked with the same token, and each distinct `[AirlockCheck]`
agreement or disagreement is logged once. The native path is statically proven
only; retire `SuitProtocolAirlock.psc` after in-game agreement through a full
outward cycle and return, with and without the companion in the chamber.

Once accepted, the request remains held while the chamber cycles, including
the both-doors-closed interval. Return requires the outer door closed, inner
door open/opening, vanilla's inside-airlock keyword, and vanilla's independent
helmet safety conditions. The initial safe/open-inner state cannot immediately
cancel the request: a return requires observed cycle progress. A request that
never progresses and stays safe releases after three seconds. Leaving the
chamber into actual exposure hands control back to ordinary environment policy.

The inside-airlock keyword together with confirmed helmet safety identifies
sealed pockets inside exterior cells on airless planets. That evidence takes
precedence over the planet/location's exterior classification, but an explicit
environment report still takes precedence. The keyword alone cannot permit
removal when vanilla's safety checks fail.

The existing automatic companion participates only when the same chamber
contains that companion. Its existing scene ownership and stagger rules remain.

## Supported content and limits

- Supported: direct activation of the authored outer door in a loaded vanilla
  `SQ_Airlock` chamber, with a confirmed exposed exterior on its other side.
- Unsupported: custom control panels/quests, scripted teleport airlocks without
  these links, and interior cells whose outside environment is unknown. Those
  retain ordinary vanilla-driven helmet behavior.
- Discovery uses the nearest matching chamber within 12 metres; occupancy is
  still required. Ambiguous adjacent/overlapping chambers can conservatively
  miss a request. No geometric LOS ray is used for this path.
- Reports refresh every 0.25 seconds, have a two-second deadline, and expire
  after three seconds without fresh evidence. A cycle holds for at most 60
  seconds, even if doors stay stuck. Loading, cell changes, reconciliation,
  disabling anticipation or leaving Automatic mode clear it. Tokens survive
  resets so delayed replies cannot revive an old cycle.

## Validation

Native build and production Papyrus compilation pass. All 144 core test groups
pass, including activation/occupancy gates, full cycle/return, stale replies,
cell/load-style reset, disabled mode, poll loss, stuck-door bound, rejected
request, exterior handoff, breathable-interior precedence, and independent
handling of paired inner/outer activation replies in either completion order.

Background integration passed on 2026-10-21 in the real Luna relay airlock
(`LC126MoonbaseExt04`, chamber `00003DB4`, inner `00003DB5`, outer `00003DB2`).
The fixture's quest-locked doors were unlocked only in the disposable world;
Sarah was disabled there to isolate player behavior. Checks observed:

- a real inward cycle producing `BREATHABLE / AIRLOCK_INTERIOR` and normal removal;
- outward activation producing anticipation and a sealing scene at 11:11:46.724,
  before vanilla exposure at 11:11:50.099 (about 3.4 seconds of lead time);
- completed sealing with anticipation still held while the outer door was open;
- return releasing anticipation only with safe-inside evidence and the outer
  door closed/inner opening, followed by normal removal;
- activation of the same door from five metres toward the room, outside the
  chamber trigger, producing neither anticipation nor sealing.

Run: `build/companion-acceptance/artifacts/20261021-151008-428-SuitCompanion`.
The `*-airlock-Prepare.json`, `*-airlock-Cycle.json`, and
`*-airlock-OutsideChamber.json` results all passed. Background commands used
scripted placement and native activation, with camera yaw set independently;
natural input, animation appearance and other layouts remain unverified.

Companion checks also passed in run
`20261021-160254-527-SuitCompanion`, using the same deployed DLL and scripts
recompiled from the same production sources. Sarah remained the automatically
discovered follower; test-only restraint and placement kept her from operating
the doors during each case:

- In the same chamber, Sarah started her own sealing scene **2.004 seconds**
  after the player, reached sealed, and removed independently after return.
- Five metres behind in the breathable room, outside the chamber trigger, she
  stayed unsealed while the player cycled outward.
- Told to wait, she was released to vanilla presentation and received no owned
  airlock animation. Following was restored after the check.

All four `*-airlock-*-companion.json` results passed. The owned game closed
normally with exit code zero; temporary MO2 directories were removed. This
validates the occupancy, ownership, scene and timing behavior in the controlled
fixture; natural follower pathing and visual motion remain separate acceptance.

Earlier failed runs are retained: `20261021-145845-385-SuitCompanion` exposed
paired activation events consuming one pending token;
`20261021-150544-078-SuitCompanion` exposed an unavailable CommonLib linked-ref
function (ID 0). The final implementation removed that native call, keeps all
door-link reads in Papyrus, and accepts independent bounded activation tokens.

The exact tested DLL, matching PDB, airlock PEX/source, and native PEX/source were
backed up and deployed at 11:13 EDT with Starfield stopped under the runner lock.
All six hashes match; unrelated installed files and original seed-save hashes
are unchanged. Receipt:
`build/local-deployment/20261021-111303-airlock-cycles/deployment.json`.
DLL SHA-256: `6DFBAF4504CED9E5DA13F416059B18B0EC0B5FEE07710869F9B0985A19EFD139`.
Airlock PEX SHA-256: `ED1C745B09DA96C8D5FE4FF12F681358323CBD8A77D9F93F098DD04CE23098F4`.
This is a locally tested development build, not a published release.
