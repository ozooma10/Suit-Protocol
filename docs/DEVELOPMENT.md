# Development notes

## Ownership and execution

Settings/Papyrus and player equipment callbacks enqueue commands.
Equipment callbacks copy the form ID and equipped flag. Inventory queries run
when commands are drained, and old-world commands are discarded by epoch.
An SFSE permanent task posts a coalesced tick to OSF Animation Engine Services 1.0.
Engine work runs in its verified frame drain. A mutex protects protocol state but
does not establish an engine execution context. Never move actor values, inventory,
or scene graph work onto an arbitrary SFSE task.

Suit Protocol owns no worker thread or native morph hooks. Engine work,
including scalp-hair opacity, uses Animation's service.
The current Animation service drains posts after Main update at
`REL::ID(99488) + 0x2D6`. Suit Protocol allows one outstanding frame post.
The command mutex protects producers; the recursive protocol mutex protects
status reads and synchronous scene callbacks that can reenter during scene
start/stop. These locks do not choose the engine execution phase.

The 2026-10-20 presentation choice is hair fading only; see Hair presentation below.

Equipped-helmet lookup is lazy and cached, including the no-helmet result.
Equipment events, reconciliation, world reset, loading ticks, and the end of
loading invalidate it. Normal idle frames do not walk inventory. The profiler's
`helmetInventoryScan` zone counts/times actual scans so this can be checked live.
Player 3D is read afresh each actor frame: appearance work can replace it without
changing equipment. The shared `ActorFrame` retains that frame's root sample for
availability, proxy and hair work, invalidating it around native scene/apparel
changes and at every accepted scene event. It never retains a sample across
frames. Hair maintenance returns immediately when it has no work.

Each available actor frame reads the breathable-hide preference (B120B) and
force-hide override (B120D) through the guarded accessor so external cosmetic
writes remain observable. A full policy check evaluates the last two AND
conditions of vanilla CNDF B1208, which delegate the not-breathable (B1205)
and hazard (11F365) rules. B120B alone records the inventory preference.
During stable play the full check runs on the first frame at or after 50 ms
when either the intended or observed helmet is open, or 200 ms when both are
sealed. Same-cell weather and keyword changes can take that interval plus
frame scheduling time to appear. Travel, equipment changes, new cosmetic
writes and state-changing commands trigger fresh samples. Pending motion,
active scenes and held poses check each actor's helmet policy every frame.
The player's separate cell, ship and atmosphere probe keeps its 50/200 ms
deadline during motion. An identity change, external cosmetic write, change
in helmet safety, or relevant command also refreshes that evidence immediately.
`DebugDumpPerf` counts the full actor policy checks.
The 1.16.244 condition-list evaluator follows `TESConditionItem+8` (RVA E467CF);
CommonLib's partial declaration incorrectly places `next` at zero. Condition
evaluation also copies through context offset 0x68 (RVA E478E1), beyond the
declared 0x68-byte structure. The local wrapper supplies the zeroed native tail
and validates the three vanilla conditions once at initialization. No hook or
dependency checkout modification is involved.

`HelmetPresentation` remembers the baseline and last written value for each
temporary override. A differing external write relinquishes ownership. Natural
endpoints restore the baseline; an exposed-side equip can temporarily force-hide
the worn helmet until its cue. This changes only cosmetic values, never equipment.
OSF Persistence API 1.0 saves the six ownership bits in client `SUIT`, record
`HELM` version 1. Load/revert callbacks exchange scalar state only; a generation
check prevents an old frame from overwriting a newly loaded snapshot. All actor
value reads/writes remain on Animation's frame drain. Missing persistence disables
the runtime rather than allowing temporary overrides to corrupt saved preference.

An explicit companion session also holds `ActorShouldShowSpacesuitCosmetic_AV`
(`A73F8`) at 1. NPC helmet visibility depends on this full-suit prerequisite:
the equipped suit and pack remain visible throughout the held/stowed cycle too.
Release restores the original value. A differing external write, native
settlement suppression, force-hidden suit, or missing equipped suit releases the
session instead of fighting native policy. The player does not acquire this
override. Initialization validates the relevant `E55E4` and `BEA53` conditions;
evaluation and writes use the same guarded frame-drain path as helmet values.

Companion persistence uses `COMP` version 3: a form ID, nine ownership bits
(including suit-show bits 6 through 8), and the automatic/manual binding flag.
Player persistence uses `HELM` version 1. Only these current record formats are
accepted. The write journal covers all three values so a
save during restoration can recover either side of each write. Diagnostics now
include suit-show, permission, external change and ownership; they still describe
native presentation inputs, not a renderer geometry inspection.

Departure anticipation is implemented; see [departure sealing](DEPARTURE_SEALING.md).
The activation-based transit hold also protects an already pending removal when
an unlocked teleport door in the player's current cell is activated. It copies
only the target form ID into the epoch-checked command queue; form/extra-data
inspection and presentation work run on the frame drain. Non-door activations,
ordinary doors, locked doors, manual requests, and stale commands do not arm it.

Installed 1.16.244 Address Library ID 838217 resolves to the activation source
object at RVA 0x5977888; its vtable at RVA 0x4B98800 was rechecked in the executable
and is validated once before registration. CommonLib's getter remains unmapped.
The departure hold ends on a cell change, reconciliation/load, mode change, or
cancellation of the pending removal. An abandoned activation expires after 30 s
and resumes the ordinary wait; repeated events do not extend an existing hold.

Departure can retain the old breathable cell before `FaderMenu` even opens.
The activation hold reports `kLoading` until that cell changes. Availability also reports
`kLoading` during that fade, independently of `IsLoading()` and world-reset
reconciliation. An automatic pending request with that deferral retains its
committed presentation and resets its timeout/safe-dwell clocks; it cannot start
motion or use an instant fallback, including with Instant style. Once the fade
ends, the destination policy can cancel the old request or begin a fresh bounded
wait. Ordinary weapon and scene deferrals still use the built-in timeout.

Profile hot reload exists only in test-hook builds, where `profiles.json` is
re-read about once a second; release builds perform no periodic profile-file
reads. The profile and fit-catalog paths are fixed under
`Data/SFSE/Plugins/SuitProtocol/`; there is no load-time settings file.

Test-hook code lives in `RuntimeServiceTestHooks.*`. Production files call
every hook point unconditionally; production builds link the no-op stubs in
that file's `#else` branch, and `FrameProfiler::TestScope` records nothing.

The process-lifetime service retains Settings and Animation subscriptions.
WorldReset only advances the command epoch and marks state invalid in its
callback. The next permitted frame drops old handles, cleans up the owned clone,
and reconciles after loading. Scene callbacks during pending reset/reconciliation
are ignored. Native scene cues otherwise remain synchronous for authored swaps;
events inside StartScene buffer until the returned handle identifies their owner.

Protocol uses IRuntime for side effects. Pre-commit interruption rolls back;
post-commit interruption finishes the visible state. A held-dwell countermand
chooses held-to-head; after hold.exit it restores hip ownership and uses the hip
pickup. Failed animated unseals retain the helmet.

OSF owns each scene's hand prop. Suit owns one hip Clone3D, retains its exact
pointer/root, and detaches only that object. Equipment changes destroy it;
ordinary root regeneration rebinds it. Clone, target lookup, and attachment are
staged across frames. Stow is rigid; do not reintroduce the rejected procedural
or native spring motion. Both approaches were removed after player testing.
See `authoring/SCENE-CONTRACT.md` for masks and cues.

Proxy setup validation also uses bounded SEH-protected reads (`SceneGraphRead`)
instead of per-field VirtualQuery. The old clone/attach/detach timing zones
included those diagnostic queries, so their 9/59 ms setup spikes in the
2026-10-16 13:45 playtest did not isolate native engine cost. Keep the runtime
fingerprints, NiRTTI, cycle/duplicate, child-index, ownership, and postcondition
checks. Reads guard the fields actually consumed; they do not first scan every
byte of a retained object or child array. This requires the same retained objects and
verified frame drain; it does not permit worker-thread mutations.
`proxyCloneNative`, `proxyAttachNative`, and `proxyDetachNative` now time only
the native calls inside the existing zones. Successful setup logs total and
native costs even below the slow-frame threshold. Clone/lookup/attach staging,
stashed reuse, animations, cues, and hair/hood cleanup are unchanged. The focused
2026-10-16 live run measured idle at 0.0124-0.0154 ms/tick with zero inventory
scans in unchanged-equipment windows. Warm scene starts were 0.338-0.388 ms;
the first removal's cold start was 3.135 ms. The status document at commit
`6a0519f` records the scope, measurement limits, and equipment/save-load results.

## Coding style

Follow OSF UI/Settings's direct engine access where the contract is established.
Keep checks for nullable gameplay state, external settings/profiles/API results,
owned-object lifetime, and load/reset boundaries. Avoid auditing engine internals
on every successful call: `Clone3D` uses normal virtual dispatch without a
vanilla-function fingerprint, exact reference-count test, or before/after
base-form memory comparison. The returned model still has to exist and be usable.

The raw scene-graph wrappers retain their one-time ABI checks because the
CommonLibSF node layout/virtual declarations used here are incorrect. The
1.16.244 runtime gate and guarded hide-value cache read remain: that code uses
raw offsets and an exact function RVA and addresses a recorded equipment race.
Those are explicit engine integration constraints, not general null-check policy.

## Hair presentation

Contact scenes fade scalp hair by opacity only (cue frames in
`authoring/SCENE-CONTRACT.md`): equip fades it out before the seat, removal hides
it under the worn helmet and fades it back in once the shell lifts.
`HairVisibility` scans only `BSFaceGenNiNodeSkinned`, matching vanilla scalp
names or the selected hair/extra-hair head-part models, and rematches only when
that facegen object list changes. `GeometryModelFade` re-keys the matched geometry
to one private renderer Model and writes its fade; its header records the
1.16.244 contract. A restore requested under a just-sealed helmet waits up to 1 s
for the native helmet to hide the hair, then restores invisibly (or fades in if
it never did). Interruption, reconciliation, completion and loading restore
opacity; a world reset releases the private Model without writing retired
geometry. No head-part, inventory, morph, or face rebuild is performed.

Snapshots use bounded SEH-protected reads with image/RTTI validation in the
verified frame drain. Do not use the diagnostic VirtualQuery helpers per node or
per field here: an early hair candidate produced 160-804 ms ticks on that path.
The profiler exposes hairMaintenance plus nested hairUpdate, hairLookup,
hairSnapshot, and hairMatch costs.

The temporary APP_CULLED scalp suppression (`hair.hide`/`hair.release`), the
fitted-hood reveal, Hat/HideEar compression, and their request-file probes are
retired. Their designs and live evidence remain in Git history, in the status
document before commit `7099c50`.

## Settings

The shipped `osf.suit-protocol.json` schema defines menu/defaults/native hotkeys.
InstallSettings runs at kPostLoad, after Settings loads schemas. It subscribes
before reading a coherent typed registry snapshot, copies borrowed values,
validates via SettingsBridge, and queues a coalesced LiveSettings update.
Callbacks have no engine-thread guarantee. Exceptions stay within callbacks.

The apply command updates RuntimeService and runtime settings together; protocol
timing is a built-in `ProtocolConfig` that tests may shorten but nothing applies
at runtime. Invalid snapshots retain prior values. Tests pin schema/C++
defaults. The menu has one General group: control mode, companion animation,
hip display, and two optional hotkeys. Mode values are `automatic` and `manual`.
Departure anticipation, the exposed-air removal guard, and timing are built in; they have no settings parser or saved overrides. Unknown
keys and invalid values are rejected. If Settings is absent, an error is logged
and Papyrus can still use defaults.

Suit Protocol is unreleased. Maintain only the current settings/profile layout,
script API, and save formats. Remove obsolete code and update fixtures directly;
do not add migration, retired-key lists, aliases, or wrappers for prior development
builds. Game and dependency version validation remains required.

`sdk-lock.json` records each copied header's upstream commit and SHA-256 with
line endings normalized to LF. The runtime requests Animation Scene API 2.0,
Engine Services 1.0 and Persistence 1.0. The Settings headers come from v1.1.2.

## Build and verification

Follow the root README; `build/revival` avoids pre-archive PCH paths. Core tests
cover safety, request ranking, interruption, synchronous startup, held exit, world
reset, failures, settings, profiles, and the shipped manual cue cycle. They do
not establish rendered placement or actual game lifecycle behavior.

## Private acceptance harness

Private acceptance tools find the sibling `OSF Test Harness` by default;
`SUIT_TEST_HARNESS` selects another checkout. Candidate companion fixtures use
`-CandidateDll` (or `SUIT_TEST_DLL`), defaulting to
`build/testhooks/windows/x64/releasedbg/Suit Protocol.dll`. Build that candidate
with test hooks enabled before starting the fixture. Updated companion dump
waiters require the DLL's `[CompanionDump] end` marker, after all helmet details.
Runner source snapshots now use the attempt timestamp in their filename.

## Runtime profiling

`test/game/Run-Performance.ps1` records matched idle, arrival, two-actor motion
and populated-interior windows in a private `Test-Companion.ps1` session.
`-CandidateData <repo>/dist` stages current content in that owned test mod while
retaining the installed tuned profile. `tools/Summarize-Performance.py` extracts
inclusive totals, individual zones and the helmet and follower sampling counts.
With `suit_test_hooks=y`, the existing profiler also records fixed-storage latency
histograms (percentile upper bounds), native condition/identity/companion detail,
lock waits, command batch sizes and departure scan/base-acquisition counts.
These additions are absent with the required production configuration `n`.
The [December companion and helmet profile](archive/FOLLOWER_AND_HELMET_PROFILE.md)
and the [October performance pass](archive/PERFORMANCE_OPTIMIZATION.md) record
the measured workloads and build identities.

`DebugDumpPerf` also reports `departureScan` and `ownedRigSync` detail zones.
Measure these in a large interior and during handoff settling before adding
long-lived caches. Door availability/position can change in the same cell;
rig maps can rebuild in place. A cached matching index alone cannot preserve
the owned-node uniqueness check. Child-array headers are shared only before
native mutation; postconditions always re-read the array. Snapshot traversal
uses an allocation-free bounded set and retains its 512-object cap and SEH guards.

## Papyrus compilation

Run from the project root:

```powershell
$compiler = 'C:\Program Files (x86)\Steam\steamapps\common\Starfield\Tools\Papyrus Compiler\PapyrusCompiler.exe'
$imports = @(
  "$PWD\dist\Scripts\Source",
  'C:\Modding\Starfield\PapyrusSource'
) -join ';'
$flags = 'C:\Modding\Starfield\PapyrusSource\Starfield_Papyrus_Flags.flg'

& $compiler "$PWD\dist\Scripts\Source" "-i=$imports" "-f=$flags" "-o=$PWD\dist\Scripts" -all
```

If the flags file is instead installed under the game directory, point
`$flags` at `Data\Scripts\Source\Starfield_Papyrus_Flags.flg`.

## Tuning and diagnostics

Profile hot reload keeps prior values on parse failure. Deployment preserves the
existing profile. Use the shipped profile as the reference for attachment and
handoff fields. The game pauses on focus loss, so reload lands after refocusing.
Avoid changing a profile mid-transition.

DebugDumpHelmet reports identity, profile, transforms, model paths, clone
failures, and the hair fade state. `[Hair]` and `[HairFade]` entries record
matched scalp objects and fade targets. `[GeometryFade]` records renderer
Model binding and restoration for scalp hair and first-person helmets.
DebugDumpProtocol reports state, requests, blockers, and environment.
DebugDumpPerf reports per-zone costs and resets after the frame; frames >=4 ms
log an attributed breakdown. Diagnostics run from the same permitted frame.

## Policy API

RequestState(sealed, kind = 2, instant = false). Kinds, weakest to strongest:
0 automatic (vanilla's decision), 1 exposure (predicted or confirmed airless
exposure; seal only), 2 manual (player choice). Pass `instant = true` for a
swap without a scene. A request never replaces a pending or active request of a
stronger kind.
Invalid kinds and unseals with a seal-only kind are refused and return false.
SetEnvironmentState: 0 release to classifier, 1 breathable, 2 exposed. Explicit
evidence expires across identity/load boundaries. Unknown never automatically
unseals; confirmed exposure takes precedence.

Automatic mode observes vanilla's preference plus environment decision
(`VanillaPresentationObserver`), separately from committed presentation. Returning
to the committed state through a door cancels a deferred automatic request.
Automatic and exposure requests are
automatic. They wait while `Context::deferral` is set and they would animate.
After `deferralTimeoutSeconds` or a permanent deferral (no fitted profile),
they take the silent instant swap. The fallback never unseals outside a
confirmed breathable reading. Failed automatic scenes take the same swap
instead of the manual refusal. The classifier gates unseals, and in both modes
confirmed exposure submits a deferrable exposure seal. Combat only arms the post-combat calm. The retired ship-exit event
sinks are removed; anticipatory sealing remains roadmap step 6.
Sprint/airborne detection is kinematic
(`MotionDeferralTracker`, meters from `data.location`). CommonLibSF's
`IsJumping` is unmapped on 1.16.244, and the graph-variable vslot is unproven.

Weapon deferral reads `(player->actorState2 & 7) >= 3`, matching the installed
1.16.244 Papyrus `IsWeaponDrawn` callback at RVA `0x1FD1490` (actor offset `0xFC`).
The AI process `weaponAlertDrawn` flag misses a pistol held at rest. Aiming still
blocks independently. The native callback bytes and registration are retained
under `build/deferral-acceptance/native-weapon-*.txt`; the background acceptance
fixture calls the real Papyrus DrawWeapon/SheatheWeapon functions.
