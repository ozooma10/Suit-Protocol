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
- Follow-Game observation: an external display-policy change is restored,
  animated, and committed.
- Load reconciliation and transient-proxy cleanup seams.
- Manual/external native Papyrus API.
- Comment-tolerant JSON settings and a helmet-profile schema example.
- Offline unit tests for safety, timing, interruption, and fallback behavior.

The bundled OSF scenes deliberately use vanilla salute animations as temporary
technical-spike content. They prove precise cue handling but are not release
animation assets.

## Not implemented yet

- Runtime extraction and attachment of the equipped helmet mesh.
- Authored helmet handling animations.
- Ship-exit anticipation and generic airlock registration.
- Verified flashlight state access, Wwise audio, visor overlay, and OSF UI
  settings/hotkey registration.
- Automatic environment classification. External callers can already feed the
  safety state through `SuitProtocolNative.SetEnvironmentUnsafe`.

These omissions are isolated behind runtime interfaces; none require changing
the tested transaction logic.

## Requirements

- Starfield 1.16.244 (the build currently verified by the local CommonLibSF).
- A matching SFSE and Address Library.
- OSF Animation with native Scene API ABI 1.2 or later.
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

`SetEnvironmentUnsafe(true)` always schedules a critical seal. With the default
settings, becoming safe does not automatically unseal.

## License

GPL-3.0-or-later. CommonLibSF and OSF Animation carry their own GPL terms and
modding/linking exceptions.

