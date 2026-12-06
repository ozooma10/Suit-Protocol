# Companion helmet support

Automatic enrollment uses an independent actor runtime and protocol.
Both helmet control modes enroll each active human follower with a standalone helmet
when **Animate companion** is enabled (default). The companion uses its own native breathable/hazard
conditions, independently of the player's preference and environment overrides.

[Recorded Sarah/player retests](archive/COMPANION_VALIDATION.md) cover state isolation,
recovery and sampled handoffs on their named builds. The runtime fitting cleanup
requires fresh live checks; see [current status](IMPLEMENTATION_STATUS.md).

## Implemented

- `StarfieldRuntime` binds equipment, model selection, native hide values, hair
  fading, scene props and the hip clone to one actor. The existing player runtime
  continues resolving the player singleton; a companion retains its exact actor
  reference until frame-drain cleanup or world replacement.
- `CompanionSession` owns a separate runtime and protocol. Explicit requests can
  run while the player is animating. Scene routing checks actor/handle ownership,
  including synchronous cues before `StartScene` returns and actor-less end events.
- Suit Protocol binds a `SuitProtocolFollowerEvents` script to the player and
  subscribes to follower collection changes and each member's `FollowerState` changes. A notification
  requests a fresh native snapshot on the frame drain. Loading renews the
  subscription and takes a new snapshot. A two-second recovery read covers
  missed events. While the listener is unavailable the native reader checks
  every 0.25 s.
- `FollowerRoster` reads the `SQ_Followers` (0000D773) `ActiveFollowers` collection
  and checks each actor's `FollowerState` against the `iFollower_Com_Follow` and
  `iFollower_Com_Wait` globals. The Gang's All Here uses this collection for its
  party, so changing the main companion preserves other active sessions. The reader
  takes the quest's own read lock and calls the engine's alias lookup (Address
  Library 68420); the alias fill layout was traced from the `ReferenceAlias`
  and `RefCollectionAlias` natives on 1.16.244. The alias definition read back
  must match the requested ID and quest, otherwise the native reader turns
  itself off with one warning. Crew, nearby NPCs and quest followers are not
  selected by proximity.
- When the native roster is unavailable, the release build queries
  `SuitProtocolFollowers.Poll` about once per second. Request tokens and a
  freshness window protect selection from late replies. A partial native read keeps the
  confirmed actors current while the VM resolves the rest. Each session has its own
  recovery deadline. The player and followers share one parsed fit and profile catalog.
  Test-hook builds also
  query Papyrus while the native reader works and log distinct `[FollowerCheck]`
  comparisons across following, waiting, dismissal and load.
  If a loading pause stops all frame ticks, the existing session pauses for up
  to five seconds while a fresh query completes. Repeated unavailable reports
  cannot extend that window. Confirmed waiting/dismissal still releases at once.
- Waiting, dismissal and disabling the setting release
  automatic ownership. Other followers can enroll while an unloaded actor awaits cleanup.
  Explicit manual diagnostic bindings remain available and retain their kind.
- Enrollment requires loaded 3D, a living `HumanRace` reference and a
  carriable standalone helmet; an unfitted one animates without model correction. Unloaded arrivals retry; unsupported equipment waits for an equipment
  or roster change. External presentation changes and explicit release suppress
  immediate reacquisition until equipment, roster or mode/setting changes.
- In Manual mode, the enrolled follower starts with the player's helmet state
  when safe and follows manual equip and removal commands. An ordinary toggle
  gives the follower a random 0.35–0.9 second offset from the player's start.
  A second toggle replaces a delayed command or countermands the follower's
  motion. The follower's own exposure blocks removal and calls for a seal.
  The photo gesture and explicitly bound diagnostic actors remain independent.
- Automatic motion uses the automatic style and the companion's own combat,
  movement and body availability, with shared menu/loading guards. A new session
  adopts its current environment immediately; later environment changes animate.
  Matching automatic motions in breathable air wait until two seconds after
  the player's new scene in the same cell. This covers anticipated sealing and
  indoor removal. Actual exposure, manual requests, instant styles and actors
  in different cells bypass the delay. The delay does not consume the actor's
  clean-moment timeout. Automatic removal keeps the helmet worn while a
  companion is busy, even past the five-second timeout. If the air still
  permits removal when the companion is ready, the usual removal scene plays.
  If anticipation ends before the companion starts,
  its queued motion is withdrawn; an already-started scene finishes normally.
- Equipment changes reconcile the companion independently. Death or unsupported
  equipment requests release. Loading/unloaded 3D suspends motion; return to a
  loaded actor reconciles safely; automatic sessions retain their committed state
  across travel before observing the destination. Walking across exterior
  cells of one worldspace is not travel and interrupts nothing. Explicit release
  while unloaded remains pending until safe cleanup can run.
  Turning support back on during that pending cleanup permits re-enrollment
  afterward; it does not create a permanent explicit-release suppression.
- Dialogue preserves an already-entered, committed held pose in breathable air
  for either actor. The owned scene pauses at its current pose and resumes at its
  previous speed after dialogue, then completes the usual stow. New motion still
  waits outside dialogue. Combat, weapon draw, furniture, menus, loading,
  equipment changes and release retain their cleanup behavior. No scene or
  paused handle is persisted across a load.
- The bound companion holds native suit-show `A73F8` for the entire cycle, making
  its equipped suit/pack visible along with the helmet. Release restores the
  original value; external suit changes and native suppression release the session.
- Saves contain a `HELM` v1 player record and one `COMP` v3 record per enrolled
  follower. Each record stores the reference, nine ownership bits and the
  automatic/manual kind. Existing single-companion saves use the same format.
  Each reference resolves independently on load. Prior load epochs cannot
  publish or clear the restored values.
- Release stops the owned scene, restores native presentation and hair, and
  detaches the owned proxy before freeing the binding. World replacement discards
  the retired actor's renderer/scene references without writing its old AVs or
  traversing its retired graph. All engine changes remain in Animation's frame drain.

## Diagnostic API

The functions are in `SuitProtocolNative.psc` and its matching compiled PEX:

```papyrus
bool Function DebugBindCompanion(int aiActorFormID) Global Native
bool Function DebugRequestCompanionState(int aiActorFormID, bool abSealed) Global Native
Function DebugReleaseCompanion(int aiActorFormID) Global Native
Function DebugDumpCompanion() Global Native
```

Pass the actor **reference** FormID, not its NPC base form. Boolean returns only
acknowledge queue acceptance. Use `DebugDumpCompanion` and the `[Companion ...]`
log entries for readiness, scene handles and release completion. Bind first and
allow a normal frame for initialization before requesting a state. An explicit
binding persists until released. Other followers can enroll automatically while
that binding is active. Each actor retains its original binding kind.

For a disposable fixture, use the existing native mailbox to call these functions
after equipping a known companion with the fitted Constellation helmet. Request
sealed first if vanilla already hides it; then request unsealed while separately
using the player's toggle. Return both actors to idle and explicitly release the
companion before completing the fixture. This sequence is an acceptance plan,
not a record of a completed run.

### Starting a watched test session

A normal game started on the Default profile does not load the native test
harness. Save with the companion present, exit Starfield normally, and launch an
isolated copy through PowerShell 7:

```powershell
./tools/Test-Companion.ps1 -Action Start -FixtureSave 'C:\path\to\your-test-save.sfs'
./tools/Test-Companion.ps1 -Action Status
./tools/Test-Companion.ps1 -Action Command -Commands 'cgf "SuitProtocolCompanionTest.Bind"'
./tools/Test-Companion.ps1 -Action Command -Commands 'cgf "SuitProtocolNative.DebugDumpCompanion"'
```

The test-only binding helper requires exactly one current follower wearing the
playable or NPC-only Constellation helmet. For a different NPC, use
`DebugBindCompanion` with the confirmed reference FormID. Perform removal in a
breathable area; refusal in an
exposed location is expected. The runner copies the selected save and sidecars,
uses the shared harness lock and process handshake, and retains evidence under
`build/companion-acceptance/`. `-Action Capture -Name example` captures the current
view. `-Action Stop -Outcome passed -ResultMessage 'actual observed result'`
ends the owned session and records its result; use `failed` or `blocked` when
appropriate. Temporary MO2 profiles and mods have ownership-based cleanup.

## Validation and remaining work

On December 4, 2026, Sarah Morgan and Andreja passed the two-follower test with
The Gang's All Here 4.4.1 on Starfield 1.16.244. Both played distinct helmet
scenes on the round trip between Cydonia and Mars and responded to both manual
toggles. Waiting released Sarah alone, loading the party save restored both
sessions, and dismissing Andreja left Sarah active. The fixture placed both
actors beside the player after travel. [In-game regression](../test/game/Run-GangsAllHere.ps1)

Core tests cover independent protocols, synchronous startup cues, hair and prop
isolation, stale/foreign events, interruption, load epochs and saved ownership.
`test/game/Run-Follower.ps1`, `Run-CompanionLifecycle.ps1`, `Run-HeldDialogue.ps1`
and `Run-CompanionRecovery.ps1` provide the corresponding private-fixture checks.
All game scenarios share [Harness.ps1](../test/game/Harness.ps1); preparation
requirements and commands are in [the game test guide](../test/game/README.md).

[Companion validation](archive/COMPANION_VALIDATION.md) indexes retained accepted and
rejected runs without treating their older DLLs as current acceptance.
[Native apparel refresh](COMPANION_APPAREL.md) documents the guarded handoff.
[Airlock cycles](AIRLOCK_CYCLES.md) and [ship exit checks](archive/SHIP_EXIT_CHECKS.md)
cover shared anticipation, travel and recovery. Natural controller/movement feel,
continuous motion, broader equipment/layout coverage and natural long loads
remain unqualified. Companion sounds are listener-relative; spatial audio is
not implemented.
