# One-companion implementation

2026-10-20: first opt-in native prototype. Builds and engine-free regressions pass.
[Sarah/player retests](COMPANION_HELMET_HANDOFF.md) pass state isolation,
recovery, indoor worn-helmet endpoints and sampled removal/replacement handoffs.
Broader motion acceptance remains separate from this Sarah/Constellation fixture.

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
- The bound companion holds native suit-show `A73F8` for the entire cycle, making
  its equipped suit/pack visible along with the helmet. Release restores the
  original value; external suit changes and native suppression release the session.
- Save ownership is separate for both actors. The existing `HELM` v1 player record
  is preserved; a `COMP` v2 record stores the companion reference and nine ownership
  bits, with load-time FormID resolution. No pointers or scene handles are saved.
  Both actors reject publication from a prior load epoch. Older player-only saves
  do not enroll a companion. Earlier six-bit `COMP` v1 records remain readable.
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

The first live run exposed a hidden worn helmet despite the reported sealed
state indoors. The [visibility retest](COMPANION_VISIBILITY_ACCEPTANCE.md) records
the updated build/hash and passing indoor endpoints, overlap, release, equipment
interruption, motion-save recovery and external hiding. A mid-removal worn/held
overlap found there is resolved by the [native handoff refresh](COMPANION_HELMET_HANDOFF.md),
with full suit visibility verified after recovery. Every-frame/all-angle fade
timing, broad equipment replacement and unloaded release still need coverage.
Audio uses the existing scene's listener-relative sounds; companion spatial audio
is not implemented.

Next: add active-follower discovery, waiting/dismissal lifecycle and independent automatic
environment observation. Shared ship arrival should stagger the two actors without
blocking movement. Held dialogue and anticipatory departure remain later milestones.
