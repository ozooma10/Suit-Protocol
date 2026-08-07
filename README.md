# Suit Protocol

Suit Protocol is a Starfield SFSE/CommonLibSF prototype for transactional,
render-only helmet transitions. The helmet stays equipped. OSF Animation owns
one persistent Head / Held / Stowed overlay route; Suit Protocol commits
visibility only at authored route marks and resolves every interruption to a
valid state. The generated five-scene contract remains a compatibility fallback
when Overlay API v1.0 or the route asset is unavailable.

## Implemented in this prototype

- Native `UNSEALED → SEALING → SEALED → UNSEALING` state machine.
- Priority-aware requests and decisive critical sealing.
- Responsive automatic unsealing after a short, configurable safe-area dwell.
- Conservative automatic `UNKNOWN` / `BREATHABLE` / `EXPOSED` classification.
  Bethesda's dynamic `ENV_Loc_NotSealedEnvironment` marker proves exposure in
  decompressed locations and ships; its breathable-atmosphere condition proves
  exterior planet state; vanilla helmet policy can prove breathable interiors.
  Unproven interiors stay `UNKNOWN`, and cell/location/ship changes invalidate
  stale evidence before new reports are processed.
- Explicit non-`UNKNOWN` environment reports take precedence over automatic
  evidence. Automatic unsealing still requires confirmed breathable; the manual
  toggle only refuses confirmed exposed state (and only with the guard enabled).
- Persistent manual overrides: ordinary game policy cannot immediately undo a
  player choice; exposure, ship-exit intent, loading, or reconciliation clears
  the override.
- Cue-gated commit, pre-commit rollback, post-commit finalization, stale-event
  rejection, and idempotent cleanup.
- Render-only helmet control through
  `ActorShouldHideSpacesuitHelmetCosmeticBreathable`; no equip/unequip calls.
- OSF Animation Overlay API v1.0 startup plus synchronous marker, commit,
  station, and failure callbacks. Older OSF builds automatically use the
  generated native-scene callback path.
- Locomotion-friendly playback: OSF leaves the vanilla camera and player input
  alone while the scene role's named `"mask": "upperBody"` drives only the
  arm/chest/head chain — movement stays engine-driven and the transition plays
  over walking or running instead of fighting it.
- Player-availability gating for loading, paused menus, dialogue, furniture,
  death, combat, and drawn/aimed weapons. Cinematic OSF scenes suspend the
  cosmetic overlay route and it resumes afterward; the scene fallback retains
  the older block-and-retry behavior.
- Smart-mode observation: an external display-policy change is restored,
  resolved to the appropriate transition style, and committed transactionally.
- Player-intent ship egress: selecting **Exit Ship** from the cockpit or
  activating the current ship's load door starts a normal-speed seal before traversal.
  The actual ship-interior boundary survives the loading screen, catches direct
  exits conservatively, and permits unsealing only after boarding into confirmed
  breathable air. Landing-ramp state is not used.
- Load reconciliation that derives the persistent stow directly from the
  resolved stable state.
- Manual/external native Papyrus API.
- Worn helmet discovery through biped slot 36 plus the vanilla helmet keyword.
- An OSF scene-scoped helmet prop, selected from the equipped armor and attached
  to `R_AnimObject1` — a carrier bone the authored clip animates directly — only
  while its animation owns it. OSF destroys it on
  every scene-end path before notifying Suit Protocol.
- A contextual manual handoff: unsealing keeps the scene-owned helmet in hand,
  flows directly into one shared Held station loop currently sourced from the
  female native `UnityAstronaut` idle,
  then hands it to the persistent hip stow. Toggling again during that pause
  routes directly from the hand into the seal animation. Every animated
  Stowed/Head transition now chains the authored Stowed -> Held and Held -> Head
  edges (or the exact reverse). Overlay transitions use the same native Held dwell
  for manual and automatic unseals; the scene fallback retains its authored loop.
- A separate Suit Protocol-owned persistent stow visual attached to `C_Hips`
  only while the stable state is unsealed, riding the pelvis at its authored
  transform.
- Exact smart-pointer ownership plus equipment-change and player-3D
  invalidation cleanup for the persistent stow.
- Validated JSON helmet profiles with per-form classification and stow transforms.
- Game-thread-safe persistent-stow diagnostic and smoke-test commands.
- Offline unit tests for safety, timing, interruption, fallback behavior, and
  profile parsing.
- OSF UI settings registration under mod id `osf.suit-protocol`, live-applied to
  the running protocol through the same game-thread command queue. OSF UI owns
  every tunable; the plugin runs on the schema defaults when OSF UI is absent.
- OSF UI hotkeys for "Toggle helmet" and "Toggle held helmet", both unbound by default.

## Default Smart behavior

Every non-instant transition plays the authored animation at normal speed. Smart
behavior still distinguishes ordinary animated changes from instant safety
fallbacks:

- **Confirmed exposure:** seal instantly. Survival never waits for an animation.
- **Exit Ship or ship hatch activated:** begin a normal-speed seal immediately,
  while the player's input still feels causally connected to the helmet motion.
- **Ship interior entered:** wait for breathable confirmation, then use the
  normal safe unseal. The loading screen itself never proves safety.
- **Combat begins in breathable air:** seal instantly, unless the player
  deliberately chose to remain unsealed. After combat, hold the seal for four
  seconds before allowing the normal safe unseal.
- **Breathable environment:** wait 0.6 seconds for a stable safe reading, then
  use a normal-speed unseal. Unknown environments never trigger it.
- **Manual toggle while idle:** play the normal-speed handling animation.
- **Manual toggle while moving:** play that same normal-speed animation; the
  upper-body mask keeps locomotion under game control.
- **Second press during a transition:** countermand immediately. Before the
  visibility cue it rolls back; after the cue it cleanly finishes the visible
  state and reverses.

Every animated transition requests exactly 1.0x OSF playback, so cues follow the
authored scene timing. The former full-speed and quick-speed settings are
retired and ignored. Manual choices remain sticky against ordinary policy;
confirmed exposure, ship-exit intent, loading, and reconciliation are the
deliberate safety/lifecycle boundaries that clear them.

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

The remaining engine-sensitive work is isolated behind runtime interfaces; none
requires changing the tested transaction logic.

## Helmet profiles

`Data/SFSE/Plugins/SuitProtocol/profiles.json` is optional. Its root `default`
block is the placement every helmet without its own entry uses — on a stock
install, every helmet — and entries under `profiles` inherit it and override
only the fields they name. Without the file, the built-in Read-the-Room-style
`C_Hips` placement applies. See `profiles.example.json` for the schema. The
animation prop's `R_AnimObject1` transform is authored through the checked-in
route export and generated `suitprotocol.routes.osf.json`, because that object
belongs to OSF's scene rather than to the persistent profile owner.

For a clean animated handoff, the profile can also declare
`handoffAttachment`, `handoffHoldMs`, and `handoffSettleMs`.
`handoffAttachment` is the exact `C_Hips`-local transform that the animation's
`R_AnimObject1` carrier matches at the `suitprotocol.stow.handoff` cue. Suit
Protocol shows its persistent clone there while the OSF prop remains alive,
holds it for the configured overlap, then smoothsteps translation, shortest-path
XYZ rotation, and scale to `stowAttachment`. The handoff and final stow must use
the same node; a mismatch safely falls back to an immediate final stow.

The animation therefore bakes only the carrier bone's keyed pose. The target
transform and settle timing remain declarative profile data, so a helmet may
have its own final stow fit without re-authoring the shared handoff animation.
Older profiles without the three handoff fields retain the immediate-swap
behavior.

### Tuning the stow without restarting

`profiles.json` is watched while the game runs. Save it and, within about a
second, an already-stowed helmet moves to the new transform — no restart and no
rebuild:

1. Unseal so the helmet is stowed on the hip, and stand where you can see it.
2. Edit `default.stowAttachment` in the *deployed* copy (under your mod
   manager's `Suit Protocol/SFSE/Plugins/SuitProtocol/`, not `dist/`) and save.
3. The `[Proxy] loaded ...` line confirms the reload. Run
   `cgf "SuitProtocolNative.DebugDumpHelmet"` when you need the full resolved
   placement and transform block; normal show/hide no longer writes it on the
   game thread.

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
XYZ degrees, and scale must be in `(0, 10]`. These values configure only the
persistent stow; OSF owns the animated hand prop and its transform in the scene
definition.

Classifications are `standard`, `compact`, `oversized`, `integrated`, and
`unsupported`. Integrated and unsupported profiles deliberately create no
persistent stow.

The stowed helmet is rigid. It sits at its authored transform under `C_Hips`
and inherits pelvis and body animation, with no procedural motion layered on
top. **Show the stowed helmet** in the OSF UI settings menu is the only control
over it.

## Settings

`Data/SFSE/Plugins/SuitProtocol/settings.json` now holds only load-time keys:
`proxy.profilesFile`, `proxy.profilesHotReload`,
`integration.hideHelmetActorValue`, `integration.helmetRoute`,
`integration.sealScene`,
`integration.unsealScene`, `integration.sealFromHoldScene`,
`integration.unsealHoldScene`, and `integration.helmetHoldScene`. They are read
once at startup and cannot change while the game runs. (`profilesHotReload`
governs whether the *profiles* file is re-read live; the setting itself is not.)
`helmetRoute` selects the persistent overlay route. The five scene IDs are
compatibility fallbacks and may be removed after the minimum OSF version includes
Overlay API v1.0 everywhere Suit Protocol is supported.

Every other key moved to the in-game OSF UI settings menu under **Suit
Protocol** (mod id `osf.suit-protocol`), which is the sole owner of the control
mode, transition styles, automatic-sealing behavior, and the stowed
helmet. Changes there apply immediately to the running protocol. A retired key
left in `settings.json` is ignored, and one startup warning names every retired
key it found. Without OSF UI installed the plugin runs on the schema defaults,
which are the values the file used to ship.

The default **Smart** mode enables ship-exit anticipation, automatic safe
unsealing, adaptive transition handling, and tactical combat sealing. **Manual**
mode limits changes to the helmet hotkeys and script API, apart from the critical
exposure-seal safety path. The native hold now follows an animated manual
unseal instead of being a separate UI action. The default-on **Seal when exiting
the ship** setting applies only in Smart mode. It starts the normal-speed animation
when the player chooses to leave; an actual unsafe-environment report still
performs the critical instant fallback.

### Changed in this release

- Helmet presentation now uses one persistent OSF overlay route with Head,
  Held, and Stowed stations. Commit acknowledgement remains synchronous, Held
  dwell remains native policy, and cinematic scenes suspend/resume the cosmetic
  route. The generated five-scene document is retained as an automatic fallback.
- Manual animated unseals now flow into one unisex Held station loop sourced
  from the female native `UnityAstronaut` animation before stowing. A second
  toggle during the pose seals directly from the hand. Overlay-driven automatic
  unseals traverse the same Held station and dwell.
  **Toggle held helmet** exposes the same standalone held-pose control as
  `ToggleHelmetHold`; it requires the helmet to be stably unsealed.
- All animated transitions now use the authored 1.0x timing. The old quick style
  remains an API compatibility alias for normal playback, and both animation
  speed sliders have been removed.

- The stowed helmet's procedural spring was removed. It did not look good in
  motion, so the helmet now rides the hip rigidly at its authored transform.
  The **Procedural motion** toggle, the **Motion tuning** group, and the
  **Subdued**/**Lively** stow presets are gone with it, and any
  `proxy.spring.*` values left in a settings file are ignored.
- All tunables moved from `settings.json` into the OSF UI settings menu.
  Existing files keep working; the retired keys are ignored and named once at
  startup.
- Landing-ramp anticipation was replaced by player-intent ship egress. The
  cockpit **Exit Ship** choice and the player's own current-ship load-door
  activation now start the seal; ship-interior boundary tracking owns the
  post-load safety fallback and breathable re-entry.

## Installation

1. Install SFSE and the Address Library matching Starfield 1.16.244.
2. Install OSF Animation 1.5.0 or later for the persistent overlay route.
   Version 1.4.x remains usable through the generated-scene fallback.
3. Install the Suit Protocol archive with Mod Organizer 2 or Vortex as a normal
   Data-root mod, then enable it. Suit Protocol has no ESM and no load-order
   position.
4. Optionally install OSF UI 1.5.0 or later for the settings menu and action
   hotkeys. Without it, the native plugin uses its defaults and remains
   controllable through Papyrus/console calls.

Remove an older prototype install before upgrading so deleted bridge scripts or
backup animation files cannot survive an in-place file overlay.

## Requirements

- Starfield 1.16.244 (the build currently verified by the local CommonLibSF).
- A matching SFSE and Address Library.
- **OSF Animation 1.5.0+** recommended, providing Overlay API ABI 1.0. The
  integration feature-detects the export and falls back to Scene API ABI 1.3 on
  OSF Animation 1.4.x.
- **OSF UI 1.5.0+** (bridge ABI 1.4+), optional. It hosts the settings menu and
  the action hotkeys. Without it Suit Protocol runs silently on the schema
  defaults, and the Papyrus/console API remains the manual entry point. Settings
  need bridge MINOR 2; hotkeys need MINOR 4.
- XMake 3.0+ and a C++23 MSVC toolchain to build.
- CommonLibSF beside this directory, or `COMMONLIBSF_PATH` set to its checkout.

## Build

```powershell
xmake f -m releasedbg
xmake
xmake build suit-protocol-test
xmake run suit-protocol-test
```

Building never deploys. To deploy explicitly, set `XSE_SF_MODS_PATH` for a Mod
Organizer/Vortex mods directory or `XSE_SF_GAME_PATH` for the game root, then run:

```powershell
xmake build suit-protocol-deploy
```

The deploy target fails on copy/removal errors and verifies every copied file.

Papyrus source must be compiled after changes. See
[`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md). For a clean, verified distribution
archive, run `packaging\build-archive.ps1`; it rebuilds, tests, recompiles
Papyrus, stages an explicit allowlist, and verifies the final ZIP.

## In-game smoke test

The public API is a global native Papyrus script, so it can be called from the
console without an ESM:

`ToggleHelmetHold` below isolates the native pose for diagnostics; normal
gameplay uses `ToggleManual` and the contextual handoff.

```text
cgf "SuitProtocolNative.ToggleManual"
cgf "SuitProtocolNative.ToggleHelmetHold"
cgf "SuitProtocolNative.SetEnvironmentState" 0
cgf "SuitProtocolNative.SetEnvironmentState" 1
cgf "SuitProtocolNative.SetEnvironmentState" 2
cgf "SuitProtocolNative.SetEnvironmentUnsafe" true
cgf "SuitProtocolNative.SetEnvironmentUnsafe" false
cgf "SuitProtocolNative.ForceReconciliation"
cgf "SuitProtocolNative.DebugDumpProtocol"
```

Run `DebugDumpProtocol` at any point. The `[ProtocolDump]` log lines report the
stable, desired, visual, active, and pending states; environment, classifier
source, and manual override; the exact availability blocker; and the policy
settings that control the next decision. Its `[EnvironmentProbe]` lines include
the current cell/location/worldspace/ship IDs, exterior flags, vanilla
atmosphere result, no-oxygen markers, and the raw helmet-policy actor value.
When invoked from the console, it also writes one automatic follow-up after the
console closes so `MENU` does not hide an underlying gameplay blocker.

Proxy testing is independent of OSF animation playback:

```text
cgf "SuitProtocolNative.DebugDumpHelmet"
cgf "SuitProtocolNative.DebugStowProxy"
cgf "SuitProtocolNative.DebugClearProxies"
```

Performance is measured continuously: any game-thread frame where the plugin
spends 4 ms or more writes an attributed `[Perf] slow frame` breakdown to the
log the moment it happens, and

```text
cgf "SuitProtocolNative.DebugDumpPerf"
```

dumps the cumulative per-zone summary (worst frame included) and resets the
counters, so dump–act–dump brackets a single action such as one helmet unseal.
See "Performance validation" in
[`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md).

Run `DebugDumpHelmet` first. The SFSE log reports the resolved helmet FormID,
classification, transforms, ARMA model paths, and precise failure reason. The
initial `Clone3D` spike intentionally does not fabricate inventory objects or
load unknown model resources. If it reports that `Clone3D` returned no visual,
the helmet needs the later ARMA-model loading path.

Environment state `1` is an explicit breathable report and `2` is explicit
exposed. Those reports take precedence until the cell/location/ship identity
changes, loading or reconciliation clears them, or another report arrives.
State `0` releases the explicit report and immediately returns control to the
automatic classifier; it may therefore resolve straight back to breathable or
exposed when current evidence is conclusive.

Automatic `UNKNOWN` never permits automatic unsealing but never blocks the
manual toggle. Automatic or explicit `EXPOSED` always schedules a critical
seal, and blocks manual unsealing while "Refuse to unseal while unsafe" is on.
The compatibility call `SetEnvironmentUnsafe(true)` means exposed and `false`
means breathable. With the default OSF UI settings, confirmed breathable state
in Smart mode schedules the automatic unseal after the configured safe dwell;
`UNKNOWN` never does.

For ship-exit anticipation, use an unsealed helmet in Smart mode with **Seal
when exiting the ship** enabled:

1. Sit in a landed ship and choose **Exit Ship**. Before the loading screen,
   expect `cockpit Exit Ship selected`, then `ship exit requested`.
2. Re-enter, walk to the ship hatch, and activate it. Expect `player activated
   ship door`, then `ship exit requested`, before traversal.
3. Exit onto an exposed world. Expect `exited ship interior ... EXPOSED`; the
   critical exposure request remains authoritative even if the early animation
   was interrupted by loading.
4. Exit onto a breathable world. A pre-seal may begin, but confirmed breathable
   state should schedule the normal safe unseal rather than leave the helmet
   closed unnecessarily.
5. Board the ship again. Expect `entered ship interior ... waiting for
   breathable confirmation`; unsealing must not begin until breathable evidence
   arrives.
6. Activate an ordinary non-ship door and lower/raise the landing ramp. Neither
   should produce a ship-exit anticipation log or change the helmet.

Modded hatches that do not identify as doors owned by the current ship still
receive the post-load boundary fallback; they deliberately do not trigger a
guessed pre-exit animation.

## License

GPL-3.0-or-later. CommonLibSF, OSF Animation, and OSF UI carry their own GPL
terms and modding/linking exceptions.
