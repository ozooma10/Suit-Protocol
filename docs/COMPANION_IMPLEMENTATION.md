# One-companion implementation

2026-10-20: first opt-in native prototype. Builds and engine-free regressions pass.
No two-actor in-game acceptance has been performed on this revision.

## Implemented

- `StarfieldRuntime` binds equipment, model selection, native hide values, hair
  fading, scene props and the hip clone to one actor. The existing player runtime
  continues resolving the player singleton; a companion retains its exact actor
  reference until frame-drain cleanup or world replacement.
- `CompanionSession` owns a separate runtime and protocol. Explicit requests can
  run while the player is animating. Scene routing checks actor/handle ownership,
  including synchronous cues before `StartScene` returns and actor-less end events.
- The prototype accepts one explicitly selected, loaded, living `HumanRace`
  reference wearing a fitted helmet. Start validation with Constellation. This is
  a diagnostic actor binding; it does not discover or require an active follower.
- Manual removal requires the bound actor's native helmet-hide conditions to
  permit it. Exposure triggers instant sealing. Busy actors reject new requests;
  active motion uses the existing interruption rules. Player hotkeys affect only
  the player. Companion requests use the configured manual animation style.
- Equipment changes reconcile the companion independently. Death or unsupported
  equipment requests release. Loading/unloaded 3D suspends motion; return to a
  loaded actor reconciles to vanilla without replaying an arrival. Explicit release
  while unloaded remains pending until safe cleanup can run.
- Save ownership is separate for both actors. The existing `HELM` v1 player record
  is preserved; a `COMP` v1 record stores the companion reference and six ownership
  bits, with load-time FormID resolution. No pointers or scene handles are saved.
  Both actors reject publication from a prior load epoch. Older player-only saves
  do not enroll a companion.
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
The explicit binding persists in saves until released. No Settings switch enables
this prototype, and normal installations have no companion binding.

For a disposable fixture, use the existing native mailbox to call these functions
after equipping a known companion with the fitted Constellation helmet. Request
sealed first if vanilla already hides it; then request unsealed while separately
using the player's toggle. Return both actors to idle and explicitly release the
companion before completing the fixture. This sequence is an acceptance plan,
not a record of a completed run.

## Validation and remaining work

The DLL compiles in MSVC releasedbg. The core suite covers independent simultaneous
protocols, synchronous startup cues, hair and hip-prop isolation, unrelated/late
scene events, independent interruption, load-epoch rejection, restoration of each
actor's saved ownership and the legacy player-only snapshot. Existing scene and
profile regressions still pass. Papyrus compilation and deployment are recorded
separately under `build/local-deployment/`.

The prototype was deployed with Starfield closed. All 18 payload files were
verified; the existing profiles and unrelated mod files retained their hashes.
Receipt: `build/local-deployment/20261020-191224-companion-prototype/deployment.json`.
That directory also retains the prior installation, tracked patch, new source
files, source hashes and validation summary. Installed/built DLL SHA-256:
`1FE3F1567EAD11D236F89230B37E1D12E7CB36E74168F442106793E9F2177CCF`.

Fresh game acceptance remains required for native NPC hide conditions, overlapping
motion and renderer fades, exact actor material/fit selection, equipment replacement,
mid-fade save/load, unloaded/reloaded actors and release cleanup. Existing single-player
evidence from `1f2dc85` does not validate this refactor. Audio still uses the existing
scene's listener-relative sounds; companion spatial audio is not implemented.

Next: prove the one-player/one-companion cycle on a disposable fixture. Then add
active-follower discovery, waiting/dismissal lifecycle and independent automatic
environment observation. Shared ship arrival should stagger the two actors without
blocking movement. Held dialogue and anticipatory departure remain later milestones.
