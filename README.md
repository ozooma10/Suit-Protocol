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
- Load reconciliation and transient-proxy cleanup seams.
- Manual/external native Papyrus API.
- Worn helmet discovery through biped slot 36 plus the vanilla helmet keyword.
- A detached proxy using the equipped armor's verified world-model `Clone3D`
  representation, fingerprinted scene-graph operations, exact smart-pointer
  ownership, and `R_Wrist`/`C_Hips` attachment nodes.
- Equipment-change and player-3D invalidation cleanup for owned proxies.
- Validated JSON helmet profiles with per-form classification and independent
  hand/stow transforms.
- Game-thread-safe proxy diagnostic and smoke-test commands.
- Offline unit tests for safety, timing, interruption, fallback behavior, and
  profile parsing.

The bundled OSF scenes deliberately use vanilla salute animations as temporary
technical-spike content. They prove precise cue handling but are not release
animation assets.

## Not implemented yet

- An ARMA biped-model loader for helmets whose armor/world `Clone3D` produces no
  detached visual, and instance-specific material/mod replication.
- Final hand/stow transforms validated across vanilla and modded helmets.
- Authored helmet handling animations.
- Ship-exit anticipation and generic airlock registration.
- Verified flashlight state access, Wwise audio, visor overlay, and OSF UI
  settings/hotkey registration.
- Automatic environment classification. External callers can already feed the
  safety state through `SuitProtocolNative.SetEnvironmentUnsafe`.

The remaining engine-sensitive work is isolated behind runtime interfaces; none
requires changing the tested transaction logic.

## Helmet profiles

`Data/SFSE/Plugins/SuitProtocol/profiles.json` is optional. Unknown helmets use
the standard fallback: a grip-oriented `R_Wrist` placement for the hand and a
Read-the-Room-style `C_Hips` placement for stow. See `profiles.example.json`
for the schema.

A profile `form` may be an editor ID, a full runtime FormID, or
`Plugin.esm|LocalFormID`. The current CommonLibSF `TESFile` layout cannot resolve
medium/light-plugin sub-indices; use an editor ID or full runtime FormID for
those plugins. Position values are scene-graph units, rotation values are
XYZ degrees, and scale must be in `(0, 10]`.

Classifications are `standard`, `compact`, `oversized`, `integrated`, and
`unsupported`. Integrated and unsupported profiles deliberately create no
proxy.

## Requirements

- Starfield 1.16.244 (the build currently verified by the local CommonLibSF).
- A matching SFSE and Address Library.
- OSF Animation with native Scene API ABI 1.2 or later, and named bone-mask
  role support (`"mask": "upperBody"`, first available after OSF Animation
  1.4.0) — an older OSF ignores the mask and would freeze the whole body
  during transitions.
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
settings, becoming safe does not automatically unseal.

## License

GPL-3.0-or-later. CommonLibSF and OSF Animation carry their own GPL terms and
modding/linking exceptions.
