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
                  R_Wrist             C_Hips
                     |                 |
              scene-handle life   stable-state life
                     |
              timed cues/end
                     |
              static Papyrus bridge
```

The core never calls Starfield or OSF directly. `IRuntime` is the only side
effect boundary, which lets interruption behavior run in an ordinary test
process.

`Spaceship::RampDownEvent` is global and carries no ship payload. RuntimeService
therefore accepts it only after the current player ship has been observed in
space, consumes one event per landing, and resets on reconciliation. The event
queues a medium-high quick seal; the external unsafe-environment path remains
the critical instant fallback. No door activation or exit interception is used.

The two helmet visuals never share identity or lifetime:

- OSF Animation creates the hand prop from the equipped armor at an authored
  `osf.prop.attach` mark. It records the exact clone in the scene handle's undo
  ledger and destroys it before scene-end dispatch, including interrupts and
  load teardown.
- Suit Protocol creates a different clone for the persistent `C_Hips` stow. Its
  stable state is the source of truth: unsealed means visible, sealed means
  absent. Swap cues briefly suspend or resume it at the animation handoff, while
  `Finish`, rollback, and reconciliation always reassert the stable result.
- While stowed, a bounded damped spring produces a world-horizontal inertial
  rotation driven by live `C_Hips` motion. The rotation is conjugated into the
  current pelvis-local frame and layered over the authored profile transform,
  so the anchor follows the body without Euler interpolation or flip-prone
  animation keys. Teleports and long tick gaps reset the simulation.
- The solver models a pendulum hanging from the pelvis, so its rest target is
  always zero and the *change* in low-pass-filtered anchor velocity is injected
  straight into angular velocity (`ProceduralSpring::Update`). This replaced an
  earlier model that moved the rest target by smoothed acceleration and
  integrated the impulse away twice. Two consequences to preserve:
  - `movementResponse` changed units with that rework. Its default moved from
    `0.035` (the pre-migration `settings.json` value) to `0.55`; it is the only
    migrated default that is not identical, and
    `TestUISchemaDefaultsMatchPreMigrationSettingsFile` pins it as an explicit
    exception.
  - `_filteredVelocity` is seeded from the FIRST measured velocity after every
    reset, never from zero. Seeded at zero, the frame after a reset reads the
    anchor's whole current speed as a velocity change and injects a large false
    impulse — a reset while sprinting (equipment change, 3D rebuild, load, hitch
    longer than `resetDeltaSeconds`) slammed the helmet to the cone limit at
    constant velocity, where a pendulum must hang still.
    `TestProceduralSpringIgnoresConstantVelocity` guards this.

The persistent owner retains its exact cloned `NiAVObject` and player 3D root.
Cleanup removes only that pointer from its recorded parent. An equipment change
or player-root regeneration invalidates and destroys it; when the stable state
still requests a stow, maintenance creates a new clone against the new 3D.

## Papyrus compilation

Run from the project root:

```powershell
$compiler = 'C:\Program Files (x86)\Steam\steamapps\common\Starfield\Tools\Papyrus Compiler\PapyrusCompiler.exe'
$imports = @(
  "$PWD\dist\Scripts\Source",
  'C:\Modding\Starfield\OSF Animation\dist\Scripts\Source',
  'C:\Modding\Starfield\PapyrusSource'
) -join ';'
$flags = 'C:\Modding\Starfield\PapyrusSource\Starfield_Papyrus_Flags.flg'

& $compiler SuitProtocolNative.psc "-i=$imports" "-f=$flags" "-o=$PWD\dist\Scripts"
& $compiler SuitProtocol_OSFBridge.psc "-i=$imports" "-f=$flags" "-o=$PWD\dist\Scripts"
```

If the flags file is instead installed under the game directory, point
`$flags` at `Data\Scripts\Source\Starfield_Papyrus_Flags.flg`.

## Tuning the stow transform live

`profiles.json` is re-stat'd roughly once a second from `TickProxyMaintenance`
(`kProfilesPollFrames`, gated on `proxy.profilesHotReload`). When the write time
or size changes it is reparsed and `ReapplyProxyPlacement` re-attaches the
existing proxy at the new transform, so the iteration loop is: unseal, alt-tab
out, edit `default.stowAttachment`, save, alt-tab back — the helmet has already
moved. Edit the *deployed* copy; `xmake`'s deploy skips `profiles.json` when the
destination already exists precisely so a rebuild cannot discard the session.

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
cgf "SuitProtocolNative.DebugShowHandProxy"
cgf "SuitProtocolNative.DebugStowProxy"
cgf "SuitProtocolNative.DebugClearProxies"
```

Inspect `Suit Protocol.log` after each command. Do not tune transforms until the
log confirms a clone and the intended target node. `DebugShowHandProxy` is only
a low-level scene-graph smoke test; production animation hand props are created
from the OSF action lane. The artist-authored hand pose turns the ground-model
frame -90 degrees around local Y so the wrist meets the helmet's neck rim; its
authored action also includes the -90-degree local-Z
bone-axis conversion described below.
The standard attachment transforms were measured against the exact
Constellation suit and helmet in Blender. Starfield Animation IO gives Blender
bones a -90-degree local-Z display-axis correction. The hand guide cancels that
correction on `SP_R_Wrist_Node`. The persistent stow guide uses a captured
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
- The transpose is deliberately not inside `RotationFromRadians`. The procedural
  swing feeds that directly and composes its own result; whether the swing's
  `parentRotation` conjugation wants the same correction is untested, and its
  tuning was not part of this change.

Do not "fix" an authored angle by flipping its sign in the file. If a new angle
comes out mirrored, the convention regressed, and the fix belongs in
`RotationFromDegrees`.

`TESBoundObject::Clone3D` provides the smallest safe detached-object spike, but
it may expose an inventory/world model rather than the worn ARMA geometry and
may return no visual for armor without an inventory representation. The runtime
logs all ARMA model paths needed for the next loader spike. It does not fabricate
a reference, touch inventory, or detach a node owned by vanilla.

## Next technical spikes

1. Validate OSF's scene-owned `Clone3D` / `R_Wrist` prop and Suit Protocol's
   separate `Clone3D` / `C_Hips` stow with representative helmets, then tune
   persistent outliers in `profiles.json`.
2. If `Clone3D` has no usable visual, add a verified asynchronous BSModelDB/ARMA
   loader rather than calling unknown relocations.
3. Verify both lifetimes across interruption, equipment changes, cell
   transitions, save/load, and player 3D regeneration.
4. Replace the temporary salute scenes with authored upper-body clips (played
   absolutely under the role's `"mask": "upperBody"` whitelist) and align
   their prop-hand pose to the authored OSF action transform.
5. Validate the payload-less player-ship ramp-down event across landing, docking,
   save/load, ship switching, and nearby NPC ships. Add generic airlocks only
   after a reliable door-identity discovery spike; unknown doors stay untouched.

## External request API

`SuitProtocolNative.RequestState` arguments:

| Argument | Values |
|---|---|
| sealed | `false` unsealed, `true` sealed |
| reason | `0` unsafe, `1` manual, `2` combat, `3` external, `4` safe-area, `5` cosmetic |
| priority | `10`, `20`, `30`, `40`, `50`, `60` |
| style | `0` full, `1` quick, `2` instant |

Mutation is queued and drained on the game thread, so Papyrus callers never
invoke OSF, actor-value writes, inventory reads, or scene-graph mutations from a
VM worker thread.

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
literal table of the values `settings.json` shipped before the migration, with
`proxy.spring.movementResponse` called out as the single deliberate exception.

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

Three fields are edge-triggered rather than merely assigned. The first two live
in `StarfieldRuntime::ApplySettings`: `LoadHelmetProfiles()` early-returns while
the proxy is disabled, so enabling it at runtime must reload profiles or every
helmet silently falls back to the default placement; and `TickStowSpring()`
returns before writing `local.rotate`, so disabling the spring at runtime must
restore the authored rest rotation or the stowed helmet freezes at its last tilt.

The third is `behavior.autoUnsealWhenSafe`, handled in the
`ApplySettingsCommand` arm itself. It is otherwise read only when the
environment *changes*, so turning it on from the settings menu while already in
a safe area would do nothing until some external mod drove a full unsafe → safe
cycle. The arm re-submits the automatic-unseal request on the off → on edge when
`!_environmentUnsafe`. That stays idempotent: the request is `Priority::kLow`
and `Protocol::Submit` drops any request whose target already equals the stable
state.

### Testing without OSF UI

The plugin is fully functional with `OSFUI.dll` absent: a default-constructed
`LiveSettings` is the shipped behavior, so "no OSF UI" and "OSF UI with untouched
settings" are the same program state. To verify, rename or remove `OSFUI.dll` and
confirm the single INFO line `[Config] OSF UI not present`, that no setting
changes, and that the Papyrus API still toggles. Confirm the retired-key warning
by restoring an old `settings.json` that still contains the moved keys.
