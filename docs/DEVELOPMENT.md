# Development notes

## Ownership and execution

Settings/Papyrus and player equipment callbacks enqueue commands.
Equipment callbacks copy the form ID and equipped flag. Inventory queries run
when commands are drained, and old-world commands are discarded by epoch.
An SFSE permanent task posts a
coalesced tick to Animation Engine Services 3.0; engine work runs in its verified
frame drain. A mutex protects protocol state but does not establish an engine
execution context. Never move actor values, inventory, or scene graph work onto
an arbitrary SFSE task.

Suit Protocol owns no worker thread. Hair compression installs five narrowly
gated native morph call-site hooks; other engine work uses Animation's service.
The current Animation service drains posts after Main update at
`REL::ID(99488) + 0x2D6`. Suit Protocol allows one outstanding frame post.
The command mutex protects producers; the recursive protocol mutex protects
status reads and synchronous scene callbacks that can reenter during scene
start/stop. These locks do not choose the engine execution phase.

Hair compression is a producer-side exception to the frame-drain write path.
The drain resolves the exact live `BSFaceGenNiNodeSkinned` owner slot each active
frame, retains its FAD refcount, and publishes only a pointer identity and eased
amount. Five verified callers of ID 69535 recompute under the native FAD lock;
the hook calls vanilla first and raises only Hat/HideEar weights to the requested
amount, preserving native headgear as a floor. It owns no source-mask bits and
never touches expressions or Mask. A short publication lock never encloses an
engine call or refcount release. Non-target actors take one atomic comparison.

The native frame-update caller reuses RCX after recompute without reloading it.
`HairCompressionThunk.asm` preserves all native volatile GP/XMM results around
the scalar overlay, with Win64 shadow space, alignment and unwind metadata.
All five call destinations and the native entry are checked before installation;
an altered call site disables compression while opacity still works. Evidence
and the exact IDs belong to OSF RE module `rendering.perf_morph_hat`.

A zero target stays published until the native producer acknowledges restoration.
Then the drain drops its reference and returns to zero idle lookup work. A world
reset withdraws publication immediately; the next permitted frame releases the
reference without writing retired data. A new face-data identity inherits the
current envelope. The old broad scanning and request-file probes are excluded
from the normal build's behavior.

Equipped-helmet lookup is lazy and cached, including the no-helmet result.
Equipment events, reconciliation, world reset, loading ticks, and the end of
loading invalidate it. Normal idle frames do not walk inventory. The profiler's
`helmetInventoryScan` zone counts/times actual scans so this can be checked live.
Player 3D is still read afresh: appearance work can replace it without changing
equipment. Hair/hood maintenance already returns immediately when it has no work.

Presentation sampling reads the breathable-hide preference (B120B) and force-hide
override (B120D) through the guarded accessor, then evaluates the last two AND
conditions of vanilla CNDF B1208. Those delegate the complete not-breathable
(B1205) and hazard (11F365) rules. B120B is the inventory preference, not a native
per-area visibility result. Never use that value alone as an arrival sensor.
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

The retired ship-exit listener and ship-boundary tracker remain removed.
Anticipatory sealing is still a separate future feature. The player activation
listener now has one narrow job: hold an already pending automatic removal when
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
wait. Ordinary weapon and scene deferrals still use the configured timeout.

Profile hot reload is an authoring option, disabled by default. Set
`proxy.profilesHotReload` in `settings.json` to true only while fitting helmets;
normal play performs no periodic profile-file reads.

The process-lifetime service retains Settings and Animation subscriptions.
WorldReset only advances the command epoch and marks state invalid in its
callback. The next permitted frame drops old handles, cleans up the owned clone,
and reconciles after loading. Scene callbacks during pending reset/reconciliation
are ignored. Native scene cues otherwise remain synchronous for authored swaps;
events inside StartScene buffer until the returned handle identifies their owner.

Protocol uses IRuntime for side effects. Pre-commit interruption rolls back;
post-commit interruption finishes the visible state. A held-dwell countermand
chooses held-to-head; after hold.exit it restores hip ownership and uses the hip
pickup. Failed animated unseals retain the helmet; safety sealing can be instant.

OSF owns each scene's hand prop. Suit owns one hip Clone3D, retains its exact
pointer/root, and detaches only that object. Equipment changes destroy it;
ordinary root regeneration rebinds it. Clone, target lookup, and attachment are
staged across frames. Stow is rigid; do not reintroduce the rejected spring motion.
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
the first removal's cold start was 3.135 ms. See IMPLEMENTATION_STATUS.md for
scope, measurement limits, and the equipment/save-load results.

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

## Hair and hood presentation

Scalp hair has an independent, temporary render override: removal F62-69 and
equipping F65-71 for the raised Lin clips. The hood/hair swap occurs near shell contact instead of
after full clearance; see `authoring/SCENE-CONTRACT.md` for the trajectory basis
and remaining visual acceptance. `HairVisibility` only scans `BSFaceGenNiNodeSkinned`, matching
vanilla scalp names or selected hair/extra-hair model names. It owns only the
APP_CULLED changes it makes through the native renderer-propagating setter,
retains exact object/root references, and reapplies while
active if native appearance work exposes or replaces hair. Existing cull bits and
unrelated flags are preserved. No head-part, inventory, morph, or face rebuild is
performed. Scene traversal uses the verified NiTObjectArray layout, not the
incorrect CommonLibSF NiNode::children declaration.

Hair snapshots use bounded SEH-protected reads with image/RTTI validation in the
verified frame drain. Do not use the diagnostic VirtualQuery helpers per node or
per field here: the first live hair candidate produced 160-804 ms ticks on that
path. Proxy validation now uses the same guarded-read approach described above.
Match scalp names only when
the retained facegen object list changes; reapply native hiding to cached scalp targets.
The profiler exposes hairMaintenance plus nested hairUpdate, hairLookup,
hairSnapshot, and hairMatch costs. Release logs also report update timing and
the count of natively restored owned objects. The optimized raw-bit build measured
0.022 ms average / 0.048 ms maximum hair updates in the 2026-10-16 playtest, but
the user's screenshot still showed rendered hair. The native setter candidate
needs fresh visual and performance validation; bit readback alone is insufficient.

Do not directly write APP_CULLED. On 1.16.244, NiAVObject vslot 0x1E8 resolves to
Address Library ID 147242 (RVA 0x2BD4FF0), a two-argument wrapper around ID 147241
(RVA 0x2BD4F00). The worker updates bit 0, visits subtree vslot 0x1E0 to propagate
geometry renderer visibility, and dirties the object/ancestors. It also preserves
ancestor hiding when showing a child. Direct flag writes bypass these effects;
prewriting the bit makes the native function return early. `OSF::RE::SetAppCulled`
validates the vtable slot, wrapper target, and worker prefix once, then calls the
native setter with retained objects in the permitted frame drain. Both hide and
restore use this path, including interruption and replaced-object cleanup.

The 2026-10-17 shipped scenes no longer emit hair.hide or hair.release: the
user found the temporary hood swap jarring and selected a hair-visible playtest.
The code below remains available, but these scenes do not activate suppression
or temporary hood reveal. Native helmet appearance still controls worn hair.

When a hair-hide cue is authored, its window also reveals the equipped helmet's own fitted hood. Candidate
model stems come only from that helmet's ARMA male/female models and must identify
a flightcap, hood, balaclava, or liner. Matching accepts an exact loaded geometry
name, its `:N` suffix, and the specific `_faceBones` variant before that suffix.
Arbitrary shared prefixes still do not match. The Constellation ARMO `001E2B17` references flightcap
ARMA `001E7E74`; installed male/female NIFs name their geometry
`SpaceSuit_FlightCap_01_M:0` / `SpaceSuit_FlightCap_01_F:0` and bind head, neck,
chest, and clavicle bones. Reusing that loaded geometry preserves its native fit.
The 1.16.244 ARMA loader's MOD2/MOD3 destinations are +0x90/+0xB8, matching the
compiled CommonLib layout despite stale field comments.

The 2026-10-16 PID 19800 live check found `SpaceSuit_FlightCap_01_F_faceBones:0`
under its own `ExportScene`, directly below the actor root. Removing the helmet
kept the same mesh attached and its own APP_CULLED bit clear, but changed the
parent's APP_CULLED bit from clear to set. The parent child array contained only
that hood. Evidence: `build/hood-visibility/mesh-match-20261016-19800/hood-before-after.txt`.
Thus matching the unsuffixed NIF name and changing only the leaf cannot reveal it.

Hood geometry targets are cached. Each active tick also selects ancestors whose
entire non-null child list consists of selected hood geometry or already-selected
containers; it never selects the actor root or a container shared with an outer
helmet/body mesh. Rechecking this small branch each tick avoids retaining a stale
exclusivity decision after native topology changes. Native show/restore applies
to these containers as well as the geometry, owning only bits actually changed.
Parents that stop qualifying are restored before any new reveals. These reads
use the same fast guarded snapshot path, without per-field VirtualQuery.
Search facegen first, with a bounded actor-root snapshot fallback; retry missing
streamed geometry every six update calls. Cached objects must still belong to
the retained actor root. `hoodLookup` attributes this work in the profiler.
No mesh loading, cloning, equip changes, or actor rebuilds are added. An absent
or unrecognized separate hood leaves the existing hair timing in place and logs
the reason; this does not provide a universal cap for arbitrary modded helmets.

`TemporaryCullOverrides` retains exact objects and only the prior state of changes
we actually made. It restores the hood before exposing hair, retries failed
restores, and is shared by hair-hide and hood-show. Root or helmet changes restore
old overrides; world reset restores a reused root or discards retired references
without engine writes. `[Hood]` logs report selected addon models, matching,
native reveal, changed-branch cleanup, and restore counts. Core tests cover
ownership in both directions, external visibility rewrites, replacement, load
discard/reuse, failed restore retry, parent-only culling, multiple hood children,
shared-container rejection, and restoring a parent that becomes shared. Rendered fit,
interruption presentation, and frame cost need the user playtest.

Successful equip reveals the helmet while the hair/hood guard is still active.
`SetVisualSealed(true)` reapplies it once after the native request, then
`HandOffToHelmet` relinquishes only current scalp and exclusive hood overrides
without a renderer write. Restoring the old visible hair at this point caused
the reported one-to-two-frame flash before native appearance updates finished.
The authored F71 order is show_head, hair.release, commit. The handoff clears
current refs immediately, leaves replaced/shared targets on normal restore/retry,
and adds no persistent sealed-state maintenance. The following release and scene
finish cannot restore obsolete helmet-off bits. Native unseal owns the next
appearance change, and a later temporary window captures fresh original states.

Other transition exits release owned overrides before restoring presentation.
WorldReset records intent only. On the next permitted nonloading frame, a reused
root is restored; retired-world references are discarded without writing their
flags. Ordinary root/facegen replacement restores the retained old objects and
rescans the current subtree. Hair maintenance runs independently of hip-proxy
settings. The root/geometry lifecycle and final render timing still need live
testing; core tests cover cue ownership, both timing windows, and all exit paths.

## Settings

The shipped `osf.suit-protocol.json` schema defines menu/defaults/native hotkeys.
InstallSettings runs at kPostLoad, after Settings loads schemas. It subscribes
before reading a coherent typed registry snapshot, copies borrowed values,
validates via SettingsBridge, and queues a coalesced LiveSettings update.
Callbacks have no engine-thread guarantee. Exceptions stay within callbacks.

The apply command updates RuntimeService settings, Protocol config, and runtime
settings together. Invalid snapshots retain prior values. Tests pin schema/C++
defaults; Automatic is the default and keeps Smart's stored option id
`follow_game`, so saved selections carry over. Smart's retired keys
(`behavior.autoUnsealWhenSafe`, `behavior.tacticalSealInCombat`,
`behavior.shipExitAnticipation`) replay as ignored. If Settings is absent, an
error is logged and Papyrus can still use defaults. No legacy OSF UI
registration remains.

SDK hashes in `sdk-lock.json` normalize line endings to LF. Animation headers are
from b374bfc (1.5.0 preparation); Settings headers are from v1.1.2. Requested ABI
versions control runtime compatibility.

## Build and verification

Follow the root README; `build/revival` avoids pre-archive PCH paths. Core tests
cover safety, priorities, interruption, synchronous startup, held exit, world
reset, failures, settings, profiles, and the shipped manual cue cycle. They do
not establish rendered placement or actual game lifecycle behavior.

## Papyrus compilation

Run from the project root:

```powershell
$compiler = 'C:\Program Files (x86)\Steam\steamapps\common\Starfield\Tools\Papyrus Compiler\PapyrusCompiler.exe'
$imports = @(
  "$PWD\dist\Scripts\Source",
  'C:\Modding\Starfield\PapyrusSource'
) -join ';'
$flags = 'C:\Modding\Starfield\PapyrusSource\Starfield_Papyrus_Flags.flg'

& $compiler SuitProtocolNative.psc "-i=$imports" "-f=$flags" "-o=$PWD\dist\Scripts"
```

If the flags file is instead installed under the game directory, point
`$flags` at `Data\Scripts\Source\Starfield_Papyrus_Flags.flg`.

## Tuning and diagnostics

Profile hot reload keeps prior values on parse failure. Deployment preserves the
existing profile. Merge missing handoff fields from the sample while retaining
tuned final stow values. The game pauses on focus loss, so reload lands after
refocusing. Avoid changing a profile mid-transition.

DebugDumpHelmet reports identity, profile, transforms, model paths, clone
failures, and hair suppression/owned-bit counts. `[Hair]` log entries record
suppression requests, matched objects, native hide geometry names, and native
restore success/owned counts.
DebugDumpProtocol reports state, requests, blockers, and environment.
DebugDumpPerf reports per-zone costs and resets after the frame; frames >=4 ms
log an attributed breakdown. Diagnostics run from the same permitted frame.

## Retained policy API

RequestState(sealed, reason, priority, style): reasons 0 unsafe, 1 manual,
2 combat, 3 external, 4 safe area, 5 cosmetic, 6 predicted exposure; priorities
10 through 60; styles 0 full, 1 legacy normal-speed alias, 2 instant, 3 adaptive.
SetEnvironmentState: 0 release to classifier, 1 breathable, 2 exposed. Explicit
evidence expires across identity/load boundaries. Unknown never automatically
unseals; confirmed exposure takes precedence.

Automatic mode observes vanilla's preference plus environment decision
(`VanillaPresentationObserver`), separately from committed presentation. Returning
to the committed state through a door cancels a deferred automatic request.
Non-manual, non-critical requests are
automatic. They wait while `Context::deferral` is set and they would animate.
After `deferralTimeoutSeconds` or a permanent deferral (no fitted profile),
they take the silent instant swap. The fallback never unseals outside a
confirmed breathable reading. Failed automatic scenes take the same swap
instead of the manual refusal. The classifier gates unseals, and in Automatic
exposure submits a high-priority deferrable seal; Manual keeps the critical
instant seal. Combat only arms the post-combat calm. The retired ship-exit event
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
