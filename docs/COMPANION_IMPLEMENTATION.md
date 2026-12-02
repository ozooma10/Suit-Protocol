# One-companion implementation

Automatic enrollment uses an independent actor runtime and protocol.
Automatic mode enables one active human companion with a fitted helmet when
**Animate companion** is enabled (default). Existing saved Manual
mode selections stay Manual. The companion uses its own native breathable/hazard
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
- A read-only Papyrus query samples vanilla's follower collection and active
  companion role about once per second. Crew, nearby NPCs and quest followers
  are not selected merely by proximity. Multiple active companions are ambiguous
  and withdraw selection. Native code rejects stale, duplicate and pre-load
  reports with request tokens and a bounded freshness window.
  If a loading pause stops all frame ticks, the existing session pauses for up
  to five seconds while a fresh query completes. Repeated unavailable reports
  cannot extend that window. Confirmed waiting/dismissal still releases at once.
- Waiting, dismissal, disabling the setting and switching to Manual release
  automatic ownership. A replacement waits for the previous actor's cleanup.
  Explicit manual diagnostic bindings remain available and retain their kind.
- Enrollment requires loaded 3D, a living `HumanRace` reference and a fitted
  helmet. Unloaded arrivals retry; unsupported equipment waits for an equipment
  or roster change. External presentation changes and explicit release suppress
  immediate reacquisition until equipment, roster or mode/setting changes.
- Manual removal requires the bound actor's native helmet-hide conditions to
  permit it. Exposure triggers an animated exposure seal. Busy actors reject new requests;
  active motion uses the existing interruption rules. Player hotkeys affect only
  the player. Companion requests use the configured manual animation style.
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
  If departure intent expires before the companion starts,
  its queued motion is withdrawn; an already-started scene finishes normally.
- Equipment changes reconcile the companion independently. Death or unsupported
  equipment requests release. Loading/unloaded 3D suspends motion; return to a
  loaded actor reconciles safely; automatic sessions retain their committed state
  across travel before observing the destination. Explicit release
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
- Save ownership is separate for both actors. The `HELM` v1 player record and
  `COMP` v3 companion record are the current formats. The companion record stores
  the reference, nine ownership bits and automatic/manual kind, with load-time
  FormID resolution. No pointers or scene handles are saved. Both actors reject
  publication from a prior load epoch. A save without a companion record may
  enroll the current follower in Automatic mode. Other record versions are rejected.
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
allow a normal frame for initialization before requesting a state. A second actor
is rejected while another binding exists; release the first actor before rebinding.
The explicit binding persists in saves until released and takes precedence over
automatic selection until it is released. Automatic ownership also persists so
its native presentation values can be restored safely after a load.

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

Core tests cover independent protocols, synchronous startup cues, hair and prop
isolation, stale/foreign events, interruption, load epochs and saved ownership.
`test/game/Run-Follower.ps1`, `Run-CompanionLifecycle.ps1`, `Run-HeldDialogue.ps1`
and `Run-CompanionRecovery.ps1` provide the corresponding private-fixture checks.
All game scenarios share [Harness.ps1](../test/game/Harness.ps1); preparation
requirements and commands are in [the game test guide](../test/game/README.md).

[Companion validation](archive/COMPANION_VALIDATION.md) indexes retained accepted and
rejected runs without treating their older DLLs as current acceptance.
[Native apparel refresh](COMPANION_APPAREL.md) documents the guarded handoff.
[Departure sealing](DEPARTURE_SEALING.md) and [ship exit checks](archive/SHIP_EXIT_CHECKS.md)
cover shared intent, travel and recovery. Natural controller/movement feel,
continuous motion, broader equipment/layout coverage and natural long loads
remain unqualified. Companion sounds are listener-relative; spatial audio is
not implemented.
