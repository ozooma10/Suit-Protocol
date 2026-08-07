# Development notes

## Architecture

```text
game / auto-hide mod / manual API / OSF UI hotkey + settings
              |
              v
       RuntimeService queue
              |
              v (game-thread task)
     transactional Protocol core
        |          |                  |
        v          v                  v
 helmet display   OSF native      persistent stow
      AV           scene API          owner
                     |                 |
              scene action lane   equipped ARMO
                     |              Clone3D
              OSF scene prop           |
              R_AnimObject1           C_Hips
                     |                 |
              scene-handle life   stable-state life
                     |
              timed cues/end
                     |
          synchronous native callback
```

The core never calls Starfield or OSF directly. `IRuntime` is the only side
effect boundary, which lets interruption behavior run in an ordinary test
process.

An animated manual unseal is one two-stage OSF scene. Its first stage runs the
authored unequip clip and creates the scene-owned helmet; its second stage
reattaches that same named prop and plays the route's first-class Held station
loop, currently sourced from `UnityAstronaut/female/idle.af`.
`suitprotocol.hold.enter` marks the hand-held
phase. If the player toggles there, `Protocol` interrupts without restoring the
hip stow and routes the request through
`suitprotocol.route.helmet.held_to_head`.
Overlay-driven automatic unseals traverse the same Held station and native dwell.
The generated scene fallback retains its authored Held loop. The Papyrus-only
`ToggleHelmetHold` remains a separately tracked finite gesture for isolating the
native pose and is exposed by the **Toggle held helmet** OSF UI hotkey.

Ship egress is driven by player intent rather than ship machinery.
`TakeoffMenu_ExitShip` covers the cockpit choice. `TESActorActivatedRefEvent`
covers walk-up hatches only when the actor is the player, the target base is a
door, and both target and player resolve to the same current ship. Both event
sources are gated to Starfield 1.16.244: Address Library ID 93873 is the
PE-verified `TakeoffMenu_ExitShip::GetEventSource` function at RVA 0x1678CF0;
ID 838217 is the direct actor-activation source object at RVA 0x5977888 with the
expected event-source vtable.

The exit intent queues a medium-high normal-speed seal. Separate ship-identity
boundary tracking survives the loading screen, conservatively seals an unknown
exterior, leaves confirmed exposure to the critical path, and waits for
confirmed breathable air after entry before permitting automatic unseal. Ramp
state is not observed.

The environment classifier is deliberately proof-driven. Its precedence is:

1. Explicit non-`UNKNOWN` API report.
2. Bethesda's dynamic `ENV_Loc_NotSealedEnvironment` keyword on the current
   location hierarchy or owning ship reference.
3. Bethesda's
   `ENV_CND_NotSealedLocationDoorScript_BreathableAtmosphere` condition, but
   only while the player cell is exterior. A false planet-atmosphere result
   does not classify a sealed interior as exposed.
4. An unsuppressed vanilla breathable helmet-hide policy edge.
5. `UNKNOWN`.

The cheap cell/location/ship identity is checked every frame; the complete
keyword/condition probe is refreshed on an identity edge and every 15 frames.
An identity edge invalidates explicit and inferred evidence before queued API
reports are drained, so a report for the new environment can win in the same
tick without stale state surviving from the old one. Loading and reconciliation
clear the same evidence. `SetEnvironmentState(0)` releases the explicit report
and re-runs the current evidence rather than pinning an artificial unknown.
The probe reads `PlayerCharacter::currentLocation` and mapped relocations only;
CommonLibSF's unmapped `GetCurrentLocation`, `IsSpaceshipLanded`, and
`IsSpaceshipDocked` helpers must not be called.

In `Starfield.esm`, the outer breathable-atmosphere condition form
(`0x20E1D9`) contains one CTDA delegating to
`ENV_CND_InBreathableAtmosphere_Any` (`0x23C7B8`). Evaluating that outer item
therefore runs Bethesda's complete low/high/normal-O2 test rather than sampling
only one of its constituent atmosphere checks.

The two helmet visuals never share identity or lifetime:

- OSF Animation creates the hand prop from the equipped armor at an authored
  `osf.prop.attach` mark. It records the exact clone in the scene handle's undo
  ledger and destroys it before scene-end dispatch, including interrupts and
  load teardown.
- Suit Protocol creates a different clone for the persistent `C_Hips` stow.
  `Clone3D(nullptr, ...)` does not depend on player 3D, so maintenance now owns
  the clone as soon as the equipped inventory model is readable, including
  loading ticks before the replacement actor root exists. Skeleton-target
  lookup and the one topology attachment remain staged on later game-thread
  ticks, so those synchronous costs cannot stack into one frame. The
  clone then STAYS attached: unsealed means the profile transform,
  sealed/hidden means stashed in place at sub-pixel scale (0.0001). Hide/show
  is a cached same-parent local-transform write because topology changes are
  the measured hitch source on this subtree (2026-07-30: fresh `AttachChild`
  72–112 ms, reattach ~145 ms, `DetachChild` 35–45 ms — a detach-based stash
  was tried and reverted for exactly this), and no verified cull-flag contract
  exists on this runtime. Equipment changes detach and destroy the obsolete
  visual before staged replacement. Player-3D regeneration safely detaches but
  retains the same Suit-Protocol-owned clone unparented, then rebinds it to the
  replacement root without another `Clone3D`. `DebugClearProxies` still truly
  destroys. Swap cues briefly
  suspend or resume the stow at the animation handoff, while `Finish`, rollback,
  and reconciliation may reassert the stable result idempotently.
- OSF invokes Suit Protocol's native callback synchronously on the game thread,
  before it queues the equivalent Papyrus event. At a shared timestamp the OSF
  action lane runs before the cue lane, so `osf.prop.attach` completes before
  `stow.suspend` hides the persistent mesh. The shipped scenes still retain the
  animation prop for 100 ms after `helmet.show_head` or `stow.resume`; that is a
  renderer-facing overlap against blank-frame sampling, not callback latency.
  Lifecycle events emitted inline by `StartScene` are copied while startup is
  in progress and replayed only after its returned handle binds them to the new
  protocol transition.

- The stow is rigid: the clone sits at the authored profile transform under
  `C_Hips` and inherits pelvis and body animation, and nothing writes
  `local.rotate` per frame. An earlier release layered a procedural damped
  spring over that rest pose to make the helmet swing like a pendulum. It was
  removed in full — solver, settings, UI group and presets — because it never
  looked right in motion. Do not reintroduce a per-frame rotation write here
  without a visual bar it has actually cleared.

The persistent owner retains its exact cloned `NiAVObject` and player 3D root.
Cleanup removes only that pointer from its recorded parent. An equipment change
destroys it; player-root regeneration detaches it and rebinds the same owned
clone after the replacement 3D becomes available.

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

## Tuning the stow transform live

`profiles.json` is re-stat'd roughly once a second from `TickProxyMaintenance`
(`kProfilesPollFrames`, gated on `proxy.profilesHotReload`). When the write time
or size changes it is reparsed and `ReapplyProxyPlacement` re-attaches the
existing proxy at the new transform, so the iteration loop is: unseal, alt-tab
out, edit `default.stowAttachment`, save, alt-tab back — the helmet has already
moved. Edit the *deployed* copy; the explicit `suit-protocol-deploy` target skips
`profiles.json` when the destination already exists, so a later deploy cannot
discard the session.

Because the game pauses on focus loss, the reload lands on the first frame after
you refocus, not while you are in the editor.

A failed parse keeps the previously loaded set — `HelmetProfileSet::Load` swaps
`_profiles`/`_fallback` only on success, so the pointers in `_resolvedProfiles`
never dangle — and logs once, because the poll records the new stamp before
attempting the load.

`dist/.../profiles.json` is the tuning surface and its numbers are deliberately
unpinned; only its structure is tested. The values that survive tuning belong in
three places that no compiler checks against each other, pinned together by
`TestAuthoringSourcesMatchDefaultProfile`: `HelmetProfile::stow` in
`src/Core/HelmetProfiles.h`, `dist/.../profiles.example.json`, and `STOW_*` in
`authoring/build_blender_scene.py`. Bake all three at once, once the numbers
stop moving — the authored clip animates to that pose, so a header-only edit
leaves the animation ending somewhere the stow no longer is.

## Persistent stow validation sequence

With a vanilla helmet equipped, run these individually from the console:

```text
cgf "SuitProtocolNative.DebugDumpHelmet"
cgf "SuitProtocolNative.DebugStowProxy"
cgf "SuitProtocolNative.DebugClearProxies"
cgf "SuitProtocolNative.DebugDumpPerf"
```

Inspect `Suit Protocol.log` after each command. Do not tune transforms until the
log confirms a clone and the intended target node. Production animation hand
props are created from the OSF action lane and ride `R_AnimObject1`, a bone the
equip clip animates directly, so the authored action only turns the ground-model
frame -90
degrees around local Y; the extra -90-degree local-Z wrist bone-axis conversion
went away with the `R_Wrist` attachment.
The standard attachment transforms were measured against the exact
Constellation suit and helmet in Blender. Starfield Animation IO gives Blender
bones a -90-degree local-Z display-axis correction. The hand guide cancels that
correction on `SP_R_AnimObject1_Node`. The persistent stow guide uses a captured
live-game reference pose for `C_Hips`; the runtime attaches to the actual
`C_Hips` node so the helmet inherits pelvis and body animation. Local guide
values under either node are native NiNode transforms: copy hand values into
the OSF action and stow values into the helmet profile.

### Authored rotation convention

An authored `rotation` triple means what the authoring tool means by it. Getting
there needs one correction, proven in game on 2026-07-30: `RotationFromRadians`
builds the textbook right-handed `Rz*Ry*Rx` for column vectors, that exact
matrix reaches `local.rotate` (the transform diagnostic confirms it), and the
engine renders its **inverse**. Identity is indistinguishable, so the flip only
shows once a non-identity angle is authored — `Rx(+90)`, `Ry(+90)` and `Rz(+90)`
each rendered as their negative, and all three matched after transposing.
`RotationFromDegrees` therefore transposes its result, and that is the single
place the convention is corrected.

Two consequences when re-deriving a value:

- Inverting a rotation reverses composition order, so a pre-correction
  multi-axis triple does **not** convert by negating each angle. Re-derive it.
- The transpose is deliberately not inside `RotationFromRadians`, which stays
  the uncorrected textbook builder. `RotationFromDegrees` is the single place
  the authoring convention is applied, so a future caller that needs the raw
  matrix does not have to undo a hidden correction.

Do not "fix" an authored angle by flipping its sign in the file. If a new angle
comes out mirrored, the convention regressed, and the fix belongs in
`RotationFromDegrees`.

OSF Animation's `osf.prop.attach` path (`PropService::RotationFromDegrees`)
carries the same transpose since 2026-07-30, so a rotation triple means the same
thing in a helmet profile, in `suitprotocol.routes.osf.json`, in Blender, and in
Studio. Before that fix the scene file compensated by hand — the hand prop's
`(0, +90, 0)` meant the corrected side's `(0, -90, 0)` — so any pre-fix OSF
scene rotation found in history needs the multi-axis re-derivation warning
above, not a sign flip.

`TESBoundObject::Clone3D` provides the smallest safe detached-object spike, but
it may expose an inventory/world model rather than the worn ARMA geometry and
may return no visual for armor without an inventory representation. The runtime
logs all ARMA model paths needed for the next loader spike. It does not fabricate
a reference, touch inventory, or detach a node owned by vanilla.

## Next technical spikes

1. Validate OSF's scene-owned `Clone3D` / `R_AnimObject1` prop and Suit Protocol's
   separate `Clone3D` / `C_Hips` stow with representative helmets, then tune
   persistent outliers in `profiles.json`.
2. If `Clone3D` has no usable visual, add a verified asynchronous BSModelDB/ARMA
   loader rather than calling unknown relocations.
3. Verify both lifetimes across interruption, equipment changes, cell
   transitions, save/load, and player 3D regeneration.
4. Replace the temporary salute scenes with authored upper-body clips (played
   absolutely under the role's `"mask": "upperBody"` whitelist) and align
   their prop-hand pose to the authored OSF action transform.
5. Validate cockpit exit, player-owned hatch activation, docking doors,
   breathable/exposed exteriors, save/load, and ship switching. Confirm generic
   doors and landing-ramp motion remain inert, and that modded hatches failing
   the ownership filter still receive only the post-load boundary fallback.

## Performance validation

Everything the plugin does per frame runs inside `RuntimeService::Tick` on the
game thread, so `Util/FrameProfiler.h` treats one Tick as one frame and
attributes its wall time to zones: the disjoint Tick phases (`drainCommands`,
`proxyMaintenance`, `availabilityCheck`, `policyObservation`, `protocolTick`)
plus one-shot detail zones that nest inside them (`proxyClone`,
`proxyTargetLookup`, `proxyAttach`, `proxyDetach`, `sceneStart`, `sceneStop`,
`profilesPoll`). Profiling is
always on; its cost is two `steady_clock` reads per zone, so there is no
setting to forget before measuring.

Two outputs, both in `Suit Protocol.log`:

- Any Tick that costs >= 4 ms (`FrameProfiler::kDefaultSpikeThresholdMs`)
  immediately logs `[Perf] slow frame: total ... | zone ...` with every
  nonzero zone, so a hitch is attributed the moment it happens. `other` is
  the frame remainder no phase zone accounts for. The threshold sits above
  the benign 1-2 ms OSF `sceneStart` launches so a logged spike always
  means something worth reading; sub-threshold cost still lands in the
  `DebugDumpPerf` summary.
- `cgf "SuitProtocolNative.DebugDumpPerf"` logs the cumulative summary —
  per-zone call counts, totals, averages, maxima, the spike count, and the
  worst frame's full breakdown — then resets the counters. That reset makes
  the workflow: dump once to clear, perform the action under test (e.g. one
  unseal), dump again and read a window containing just that action.

To validate a suspected hitch (a few dropped frames is ~30+ ms): reproduce it,
then check the log. If Suit Protocol caused it, there is a matching
`[Perf] slow frame` line at that moment naming the guilty zone — the known
candidates are `proxyClone` (synchronous `Clone3D`), `proxyTargetLookup`
(skeleton traversal), `proxyAttach` (actual topology mutation), and
`sceneStart` (OSF scene launch). If the hitch shows no
slow-frame line and the summary's worst frame stays sub-millisecond, the cost
is elsewhere (OSF's own prop attach lane, the vanilla equip pipeline, or
another mod).

Measured baseline (2026-07-30, Constellation and Miner helmets): every
scene-graph topology change on the stow subtree is expensive on the game
thread. The worst captured setup frame was 132.152 ms: `proxyClone` 20.083 ms
plus `proxyAttach` 111.903 ms. Reattach measured ~145 ms and `proxyDetach`
35–45 ms. The same run exposed a second, unrelated regression: the automatic
seven-line transform dump cost 6–17 ms twice per unseal. That dump now exists
only in explicit `DebugDumpHelmet`; normal attachment logging is debug-level,
and duplicate stable visibility requests return before inventory or graph work.

Preparation now spans clone, cached target lookup, and topology attachment over
separate ticks. Clone ownership no longer waits for player 3D, so the log's
`during loading`/`during gameplay` suffix shows whether that cost landed behind
the loading screen. `LoadReconciliation` and `ForceReconciliation` are also
distinct command lines. A same-helmet player-3D replacement should log
`proxyDetach` and `proxyAttach`, but no second `proxyClone`; equipment changes
still require a new clone. None of this makes the engine's indivisible
`AttachChild` call asynchronous. Expected steady state after preparation: no
`proxyTargetLookup`, `proxyAttach`, `proxyDetach`, automatic transform dump, or
>=4 ms `proxyMaintenance` frame during a toggle cycle. If the isolated initial
attach remains unacceptable, the next step is a verified engine cull/attachment
alternative rather than moving the same topology operation to another cue.

The profiler is single-threaded by design — recording and the dump both run
on the game thread via the command queue — and `FrameProfiler` itself is pure
standard C++, unit-tested in `test/ProtocolTests.cpp`.
Counter dumps schedule their reset for the end of the current profiled frame,
so scope destructors cannot leak unframed zone data into the next window.

## External request API

`SuitProtocolNative.RequestState` arguments:

| Argument | Values |
|---|---|
| sealed | `false` unsealed, `true` sealed |
| reason | `0` unsafe, `1` manual, `2` combat, `3` external, `4` safe-area, `5` cosmetic, `6` anticipated exposure |
| priority | `10`, `20`, `30`, `40`, `50`, `60` |
| style | `0` full, `1` legacy quick alias (normal speed), `2` instant, `3` adaptive |

`SuitProtocolNative.SetEnvironmentState` accepts `0` release-to-classifier,
`1` explicit breathable, or `2` explicit exposed. Non-`UNKNOWN` reports outrank
automatic evidence until another report, an environment-identity edge,
loading, or reconciliation. Releasing can immediately resolve back to a known
state from the current probe.
Queued reports carry the current environment generation. Identity and load
boundaries advance it, reject older reports, and suppress reports submitted
during loading so old-cell evidence cannot become authoritative in a new cell.

A classified `UNKNOWN` never satisfies an automatic unseal request but never
blocks a manual one — only `EXPOSED` refuses the manual toggle, and only while
`behavior.rejectUnsafeUnseal` is on. Turning that off is the player's "unseal
anywhere" opt-out. `EXPOSED` always drives the critical sealing path.
`SetEnvironmentUnsafe` remains a compatibility wrapper: `true` maps to explicit
exposed and `false` to explicit breathable.

A manual request installs an override that rejects conflicting non-critical
policy requests. Exposure, ship-exit intent, loading, and reconciliation end
that override so safety and lifecycle boundaries remain authoritative.

External Papyrus/API mutation is queued and drained on the game thread, so VM
callers never invoke OSF, actor-value writes, inventory reads, or scene-graph
mutations from a worker thread. Request priority is preserved while queued;
OSF scene events take the separate synchronous
native path; OSF emits authored events on the game thread and the callback acts
immediately before returning to the scene runtime.

## OSF UI settings

Mod id `osf.suit-protocol`, values file `osf.suit-protocol.json`. The schema
literal lives in `src/Core/SettingsSchema.h` and is registered at runtime through
`RegisterSettingsSchema`; it is deliberately not shipped as a
`settings/osf.suit-protocol.json` drop-in, so there is no schema file under
`dist/`.

OSF UI owns every tunable. `settings.json` keeps only the four load-time keys it
resolves at `Initialize()`. The schema defaults MUST equal the C++ defaults in
`src/Core/LiveSettings.h`, because those defaults are the only remaining source
of truth for a user who never opens the menu.
`TestUISchemaDefaultsMatchRuntimeDefaults` in `test/ProtocolTests.cpp` pins the
two together, and `TestShippedSettingsFileIsLoadTimeOnly` pins the shipped file.
Those two alone would let both sides drift together in one commit, so
`TestUISchemaDefaultsMatchPreMigrationSettingsFile` is the outside anchor: a
literal table of the values `settings.json` shipped before the migration. The
`proxy.spring.*` rows are gone from it along with the feature; every surviving
migrated default is identical to the pre-migration file.

`CHECK` failures in that suite are non-fatal by design — the harness records the
failure, aborts only the current test, and exits nonzero at the end. An earlier
`std::exit(1)` on first failure meant an unrelated red test hid every parity
guard below it.

A live change must reach all THREE by-value config copies:

- `RuntimeService::_settings`
- `Protocol::_config` (via `Protocol::SetConfig`)
- `StarfieldRuntime::_settings` (via `StarfieldRuntime::ApplySettings`)

It does so in one place, the `ApplySettingsCommand` arm of `DrainCommands`, which
already runs under `_protocolLock`. Updating only the first logs as if it worked
while the protocol and the runtime keep stale values.

`OnSetting` and `OnHotkey` run on the game main thread and must stay cheap, so
they only mutate a shadow `LiveSettings` and queue. `QueueApplySettings`
coalesces: OSF UI fires the sink once per key, not once per commit, so the
subscribe replay would otherwise queue one command per setting.

`SubscribeSettings` does **not** replay synchronously. Per OSF UI's contract
(`docs/native-plugin-api.md` §7, "any thread, applied next tick") it only marks
the subscription for replay; `SettingsSubscriptions::Pump` dispatches the current
values from a later main-thread tick, and the same value can arrive twice around
that window (replay plus a queued change event). Two rules follow:

- The apply path is idempotent by construction: plain assignments plus
  edge-triggered work keyed on old != new inside
  `StarfieldRuntime::ApplySettings`. Never make the sink or the arm do something
  non-idempotent (no toggle, no scene restart, no unconditional reconcile or
  profile reload).
- `InstallUISettings()` must remain the LAST statement of the `kPostDataLoad`
  case, after `RuntimeService::Initialize()` — **not** because the sinks fire
  inline (they do not), but because they call
  `RuntimeService::GetSingleton()` and queue commands, so the runtime has to
  exist before the first `Pump`.

Because the replay is deferred, the plugin runs on the schema defaults for the
frames between `kPostDataLoad` and that first `Pump`. That is why the schema
defaults have to be the real shipped behavior rather than placeholders, and it is
a further reason not to add a startup action that depends on the user's stored
values already being present.

Two fields are edge-triggered rather than merely assigned. The first lives in
`StarfieldRuntime::ApplySettings`: `LoadHelmetProfiles()` early-returns while
the proxy is disabled, so enabling it at runtime must reload profiles or every
helmet silently falls back to the default placement.

The second is `behavior.autoUnsealWhenSafe`, handled in the
`ApplySettingsCommand` arm itself. It is otherwise read only when the
environment *changes*, so turning it on from the settings menu while already
breathable would otherwise do nothing until an external caller changed the
environment again. In Smart mode, the arm re-submits the automatic-unseal
request on the off → on edge only when `IsBreathable(_environmentClass)`.
Manual mode does not originate automatic safe unseals. `UNKNOWN` is never
accepted as safe. The request remains idempotent at `Priority::kLow`, and
`Protocol::Submit` drops any request whose target already equals the stable
state.

### Testing without OSF UI

The plugin is fully functional with `OSFUI.dll` absent: a default-constructed
`LiveSettings` is the shipped behavior, so "no OSF UI" and "OSF UI with untouched
settings" are the same program state. To verify, rename or remove `OSFUI.dll` and
confirm the single INFO line `[Config] OSF UI not present`, that no setting
changes, and that the Papyrus API still toggles. Confirm the retired-key warning
by restoring an old `settings.json` that still contains the moved keys.
