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
in `ReferenceState`):
- `GetLinkedRef` is helper 44922 on the chamber's extra-data list;
- `GetOpenState` is helper 47134;
- `IsInTrigger` is its Papyrus callback 118362, called directly with no VM.
  The VM is used only to report a None target, which never occurs;
- `IsLocked` is `GetLock(ref)` (64290) and its lock flag; `IsDoorInaccessible`
  (118516) is a door base object plus a reference form flag;
- `Is3DLoaded` reads the reference's loaded 3D root.

`Game.FindClosestReferenceOfTypeFromRef` is replaced by a scan of the player's
current cell for the nearest enabled chamber trigger (base 00046611) within 12 m.
The native read completes on the frame drain. If the cell, trigger, authored
door links or door states are unavailable, ordinary environment policy continues.
The private acceptance script independently samples the vanilla trigger, doors
and occupancy through Papyrus.

Once accepted, the request remains held while the chamber cycles, including
the both-doors-closed interval. Return requires the outer door closed, inner
door open/opening, vanilla's inside-airlock keyword, and vanilla's independent
helmet safety conditions. The initial safe/open-inner state cannot immediately
cancel the request: a return requires observed cycle progress. A request that
never progresses and stays safe releases after three seconds. Leaving the
chamber into actual exposure hands control back to ordinary environment policy.

The inside-airlock keyword together with confirmed helmet safety identifies
sealed pockets inside exterior cells on airless planets. That evidence takes
precedence over the exposed exterior for the occupied chamber. A failing
vanilla helmet safety condition keeps the helmet on.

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
- Native reads refresh every 0.25 seconds during an active cycle. A missing
  or mismatched chamber snapshot clears it immediately. A cycle holds for at
  most 60 seconds, even if the doors stay stuck. Loading, cell changes,
  reconciliation and leaving Automatic mode also clear it.

## Animated load doors to exposed exteriors

Automatic mode also anticipates sealing when the player activates an accessible,
unlocked load door (`TESObjectDOOR` with `ExtraTeleport`) in breathable air
whose linked destination resolves to a confirmed exposed exterior cell (using
the same `ENV_Loc_NotSealedEnvironment` / atmosphere check as airlocks, with
`ExtraPersistentCell` fallback for unloaded exteriors) and whose animation graph
enters `GetOpenState() == 2` (Opening) before `FaderMenu` starts — for example,
Cydonia's main gate (`002B3BC7`, ~5.5 s opening delay) or airlock/temple load
doors.

- A short confirmation window (0.25 s) waits for `3 -> 2` on the next animation
  tick, and `GetOpenState() == 2` must sustain for at least 0.75 s without
  `FaderMenu` starting before sealing engages. Locked, script-blocked, instant
  non-animated load doors (`AutoloadDoor_Cave`, `LoadElevator_InvisibleDoor`,
  etc.), and fast standard load doors (~0.45–0.70 s, such as ship hatches and
  ordinary industrial doors) therefore never trigger a clipped arm motion.
- Nearby automatic followers in the same cell (within 20 m of the door or
  player) participate under the normal breathable stagger rules.
- When `FaderMenu` begins, any still-running load-door seal scene stops cleanly
  before `PositionPlayer` executes and settles onto the head (`Sealed`) instead
  of rolling back to the hip; no new animation starts during a fade.
- Doors that open without fading release after 1.5 s, and sealing is hard-capped
  at 20 s; loading, cell changes, reconciliation, and leaving Automatic mode
  clear it immediately.

## Validation

The current native suite covers activation and occupancy, cycle progression
and return, exterior handoff, mismatched door identities, expiry and resets.
The live runner records the production cycle-start marker, the sealed endpoint,
and the return to breathable air. Running it with `SUIT_PROFILE_WINDOW=transition`
and `SUIT_PROFILE_ZONES=airlockPoll` also checks the frame budget and requires
an actual timed chamber poll.

The 2026-12-08 private run on Starfield 1.16.244 used DLL SHA-256
`4DD5EB155B99FB74B9095F65FE9ECD629B106A607B0548DB619582A10F59D04F`.
The outer-door activation started sealing in breathable air. Sarah and the
player were both inside the trigger at activation. Sarah's equip started
2.157 seconds after the player's. Both stayed sealed with the outer door open
and returned to unsealed after the inward cycle.

Activating the outer door with the player outside the trigger left the player
unsealed. Sarah stayed unsealed while standing behind the chamber. After the
vanilla wait command released her session, she received no cycle animation.
The runner repositions Sarah and checks vanilla trigger occupancy immediately
before the paired activation because she can drift after the setup run.

The paired window recorded 3,654 plugin ticks, a mean of 0.0521 ms, p99 at
or below 0.25 ms, and a maximum of 0.388 ms. Its 56 native chamber polls
averaged 0.0105 ms and peaked at 0.057 ms. These timings include the real
door, trigger and follower reads on this host. The interval includes setup
and travel between observed states. Evidence is under
`build/companion-acceptance/artifacts/20261208-181107-041-SuitCompanion/131446394-airlock-Cycle-companion.json`.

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
