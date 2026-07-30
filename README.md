# Suit Protocol

Suit Protocol is a Starfield SFSE/CommonLibSF prototype for transactional,
render-only helmet transitions. The helmet stays equipped. OSF Animation owns
the scene; Suit Protocol commits visibility only at authored cues and resolves
every interruption to a valid state.

## Implemented in this prototype

- Native `UNSEALED → SEALING → SEALED → UNSEALING` state machine.
- Priority-aware requests and decisive critical sealing.
- Patient automatic unsealing with a configurable safe-area dwell.
- Cue-gated commit, pre-commit rollback, post-commit finalization, stale-event
  rejection, and idempotent cleanup.
- Render-only helmet control through
  `ActorShouldHideSpacesuitHelmetCosmeticBreathable`; no equip/unequip calls.
- OSF Animation native scene startup plus asynchronous Papyrus cue/end bridge.
- Locomotion-friendly playback: OSF leaves the vanilla camera and player input
  alone while the scene role's named `"mask": "upperBody"` drives only the
  arm/chest/head chain — movement stays engine-driven and the transition plays
  over walking or running instead of fighting it.
- Follow-Game observation: an external display-policy change is restored,
  animated, and committed.
- Player-ship ramp-down anticipation: after the current ship has been observed
  in space, lowering its ramp starts a quick seal before the player exits.
- Load reconciliation that derives the persistent stow directly from the
  resolved stable state.
- Manual/external native Papyrus API.
- Worn helmet discovery through biped slot 36 plus the vanilla helmet keyword.
- An OSF scene-scoped helmet prop, selected from the equipped armor and attached
  to `R_Wrist` only while the transition animation owns it. OSF destroys it on
  every scene-end path before notifying Suit Protocol.
- A separate Suit Protocol-owned persistent stow visual attached to `C_Hips`
  only while the stable state is unsealed, with a configurable procedural
  spring that swings it like a pendulum hung from the pelvis.
- Exact smart-pointer ownership plus equipment-change and player-3D
  invalidation cleanup for the persistent stow.
- Validated JSON helmet profiles with per-form classification and stow
  transforms; the hand transform remains available to low-level diagnostics.
- Game-thread-safe persistent-stow diagnostic and smoke-test commands.
- Offline unit tests for safety, timing, interruption, fallback behavior, and
  profile parsing.
- OSF UI settings registration under mod id `osf.suit-protocol`, live-applied to
  the running protocol through the same game-thread command queue. OSF UI owns
  every tunable; the plugin runs on the schema defaults when OSF UI is absent.
- One OSF UI hotkey, "Toggle helmet", unbound by default.

The bundled OSF scenes deliberately use vanilla salute animations as temporary
technical-spike content. They prove precise cue handling but are not release
animation assets.

## Not implemented yet

- An ARMA biped-model loader for helmets whose armor/world `Clone3D` produces no
  detached visual, and instance-specific material/mod replication.
- Final hand/stow transforms validated across vanilla and modded helmets.
- Authored helmet handling animations.
- Generic airlock registration for non-ship doors.
- Verified flashlight state access, Wwise audio, and visor overlay.
- Automatic environment classification. External callers can already feed the
  safety state through `SuitProtocolNative.SetEnvironmentUnsafe`.

The remaining engine-sensitive work is isolated behind runtime interfaces; none
requires changing the tested transaction logic.

## Helmet profiles

`Data/SFSE/Plugins/SuitProtocol/profiles.json` is optional. Its root `default`
block is the placement every helmet without its own entry uses — on a stock
install, every helmet — and entries under `profiles` inherit it and override
only the fields they name. Without the file, the built-in Read-the-Room-style
`C_Hips` placement applies. See `profiles.example.json` for the schema. The
animation prop's `R_Wrist` transform is authored in `suitprotocol.osf.json`,
because that object belongs to OSF's scene rather than to the persistent
profile owner.

### Tuning the stow without restarting

`profiles.json` is watched while the game runs. Save it and, within about a
second, an already-stowed helmet moves to the new transform — no restart and no
rebuild:

1. Unseal so the helmet is stowed on the hip, and stand where you can see it.
2. Edit `default.stowAttachment` in the *deployed* copy (under your mod
   manager's `Suit Protocol/SFSE/Plugins/SuitProtocol/`, not `dist/`) and save.
3. The log line `[Proxy] helmet ... attached to 'C_Hips' at (...)` confirms each
   reload, followed by the transform diagnostic block.

If nothing reloads, the mod manager's virtual filesystem is likely serving a
snapshot of the file rather than the file itself. Point `proxy.profilesFile` at
a real absolute path outside the virtual tree (forward slashes are fine) and
edit that instead:

```json
"profilesFile": "C:/Modding/Starfield/Suit Protocol/dist/SFSE/Plugins/SuitProtocol/profiles.json"
```

A save caught mid-write, or one that does not parse, is reported once as
`[Proxy] live reload ... failed` and the previous values stay live, so a
half-written file never blanks the helmet. Deploys deliberately do not
overwrite an existing deployed `profiles.json`, so a rebuild will not discard a
session of tuning. Copy the values you settle on back into `dist/`.

`HelmetProfileSet::Default()` in `src/Core/HelmetProfiles.h` remains the
built-in used when the file is absent, and a test pins the shipped
`profiles.json` to it. Set `proxy.profilesHotReload` to `false` in
`settings.json` to stop the watcher.

A profile `form` may be an editor ID, a full runtime FormID, or
`Plugin.esm|LocalFormID`. The current CommonLibSF `TESFile` layout cannot resolve
medium/light-plugin sub-indices; use an editor ID or full runtime FormID for
those plugins. Position values are scene-graph units, rotation values are
XYZ degrees, and scale must be in `(0, 10]`. `handAttachment` remains accepted
for the `DebugShowHandProxy` scene-graph smoke test; production transitions do
not use it.

Classifications are `standard`, `compact`, `oversized`, `integrated`, and
`unsupported`. Integrated and unsupported profiles deliberately create no
persistent stow.

The **Motion tuning** group in the OSF UI settings menu (mod id
`osf.suit-protocol`) controls the stowed helmet's
procedural motion. `stiffness` controls how quickly it returns, `damping`
removes bounce, `movementResponse` controls swing strength,
`accelerationSmoothing` controls how quickly movement impulses are accepted,
and `maxAngleDegrees` is the hard swing cone. The spring resets after a
teleport, a long frame gap, an equipment change, or a player-3D rebuild.

The helmet hangs from the pelvis like a pendulum: only a *change* in pelvis
velocity kicks it. Running in a straight line at a steady speed leaves it at
rest; starting, stopping, and turning are what make it swing.

## Settings

`Data/SFSE/Plugins/SuitProtocol/settings.json` now holds only load-time keys:
`proxy.profilesFile`, `proxy.profilesHotReload`,
`integration.hideHelmetActorValue`, `integration.sealScene`, and
`integration.unsealScene`. They are read once at startup and cannot change
while the game runs. (`profilesHotReload` governs whether the *profiles* file
is re-read live; the setting itself is not.)

Every other key moved to the in-game OSF UI settings menu under **Suit
Protocol** (mod id `osf.suit-protocol`), which is the sole owner of the control
mode, transition styles and speeds, automatic-sealing behavior, and the stowed
helmet and its procedural motion. Changes there apply immediately to the running
protocol. A retired key left in `settings.json` is ignored, and one startup
warning names every retired key it found. Without OSF UI installed the plugin
runs on the schema defaults, which are the values the file used to ship — with
one deliberate exception, `proxy.spring.movementResponse` (see below).

The default-on **Seal when the landing ramp lowers** setting applies only in
Follow Game mode. It uses the quick animation as an anticipatory convenience;
an actual unsafe-environment report still performs the critical instant fallback.

### Changed in this release

- The stowed helmet's procedural motion was reworked. It used to derive a rest
  target from smoothed pelvis *acceleration*; it now applies the *change* in
  smoothed pelvis velocity to the pendulum's angular velocity directly, which
  is closer to how a hanging object actually behaves and reads far better in
  motion.
- Because of that rework, `movementResponse` changed units, and its default
  moved from `0.035` to `0.55`. Every other migrated default is unchanged. If
  you preferred the old, nearly motionless stow, set **Movement response** to
  `0` (or turn **Procedural motion** off) in the settings menu.
- All other tunables moved from `settings.json` into the OSF UI settings menu.
  Existing files keep working; the retired keys are ignored and named once at
  startup.

## Requirements

- Starfield 1.16.244 (the build currently verified by the local CommonLibSF).
- A matching SFSE and Address Library.
- OSF Animation with native Scene API ABI 1.2 or later, named bone-mask role
  support (`"mask": "upperBody"`), and the `osf.prop.attach` /
  `osf.prop.destroy` scene actions. Build and deploy the companion OSF Animation
  changes in this workspace before running these scenes. An older OSF build
  rejects the prop actions at scene-load time.
- **OSF UI 1.5.0+** (bridge ABI 1.4+), optional. It hosts the settings menu and
  the toggle hotkey. Without it Suit Protocol runs silently on the schema
  defaults, and the Papyrus/console API remains the manual entry point. Settings
  need bridge MINOR 2; the hotkey needs MINOR 4.
- XMake 3.0+ and a C++23 MSVC toolchain to build.
- CommonLibSF beside this directory, or `COMMONLIBSF_PATH` set to its checkout.

## Build

```powershell
xmake f -m releasedbg
xmake
xmake build suit-protocol-test
xmake run suit-protocol-test
```

Set `XSE_SF_MODS_PATH` to deploy into a Mod Organizer/Vortex mods directory, or
`XSE_SF_GAME_PATH` to deploy under the game's `Data` folder.

Papyrus source must be compiled after changes. See
[`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md).

## In-game smoke test

The public API is a global native Papyrus script, so it can be called from the
console without an ESM:

```text
cgf "SuitProtocolNative.ToggleManual"
cgf "SuitProtocolNative.SetEnvironmentUnsafe" true
cgf "SuitProtocolNative.SetEnvironmentUnsafe" false
cgf "SuitProtocolNative.ForceReconciliation"
```

Proxy testing is independent of OSF animation playback:

```text
cgf "SuitProtocolNative.DebugDumpHelmet"
cgf "SuitProtocolNative.DebugShowHandProxy"
cgf "SuitProtocolNative.DebugStowProxy"
cgf "SuitProtocolNative.DebugClearProxies"
```

Run `DebugDumpHelmet` first. The SFSE log reports the resolved helmet FormID,
classification, transforms, ARMA model paths, and precise failure reason. The
initial `Clone3D` spike intentionally does not fabricate inventory objects or
load unknown model resources. If it reports that `Clone3D` returned no visual,
the helmet needs the later ARMA-model loading path.

`SetEnvironmentUnsafe(true)` always schedules a critical seal. With the default
OSF UI settings, becoming safe does not automatically unseal.

For ramp anticipation, fly the current player ship, land with the helmet
unsealed, and wait for the ramp to lower. The log should report
`[Airlock] ... anticipating exposure` before any exit activation or loading screen.

## License

GPL-3.0-or-later. CommonLibSF, OSF Animation, and OSF UI carry their own GPL
terms and modding/linking exceptions.
