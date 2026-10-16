# Suit Protocol

Suit Protocol animates a helmet between head, hand, and hip while the real helmet
stays equipped. Version 0.2.0 revives the prototype on current OSF Animation scenes
and OSF Settings. The first acceptance target is the vanilla **Constellation Space
Helmet**, in third person. Native and offline checks pass; fresh in-game visual
acceptance is still required.

## Requirements

- Starfield 1.16.244.0, matching SFSE, and Address Library.
- OSF Animation 1.5.0+: Scene API 1.3 and Engine Services API 3.0.
- OSF Settings 1.1.2+ for the menu and native hotkeys.

Suit Protocol no longer calls OSF UI, Studio Link, or Animation's removed overlay
API. The five `suitprotocol.route.helmet.*` identifiers are ordinary scene IDs.
SDK provenance is recorded in `sdk-lock.json`.

## Manual cycle

1. Enable the mod and dependencies in MO2 and start through SFSE. No ESM is needed.
2. In OSF Settings, choose **Suit Protocol**, **Manual**, and **Adaptive** or **Full**
   manual style. Bind **Toggle helmet**; both hotkeys start unbound. Existing saved
   settings are respected, so explicitly select Manual after upgrading.
3. Equip the vanilla Constellation helmet in a breathable area, holster your weapon,
   and use third person. Disable vanilla automatic helmet hiding for this test.
4. Toggle: head -> hand -> three-second pause -> hip. After stowing, toggle again:
   hip -> hand -> head. Press during the held pause to seal directly from the hand.
   **Hold helmet briefly** is an optional hip -> hand -> pause -> hip gesture.

Manual is the new default. Confirmed exposure still seals immediately. Smart
policy remains available; broader environment/combat/ship validation is deferred.
A failed animated unseal keeps the helmet visible; sealing retains its instant
safety fallback.

Head-contact clips use `upperBody`; held and hip motion use `rightArm`. This uses
the authored upper-body pose in place of the retired dynamic neck/head contact
override. Off-axis head looking needs visual acceptance.

Equipping now uses Lin's opening-cinematic helmet motion, with a 0.4-second
blend from pickup or held pose and the original lift/adjustment speed. The normal
toggle uses it automatically. Removal now uses the accepted trimmed, reversed
Lin motion, blending into the existing held/stow sequence. Both directions keep
their separate hood/hair timing and interruption cleanup. The current candidate
raises and tilts both helmet paths for rear-view clearance, with both hands
following the shell and slightly wider hood windows. Seated fit is preserved;
the refined transit needs a fresh in-game visual check.

## Installation and migration

Install the Data-root payload as a normal mod. Remove old `suitprotocol.routes.osf.json`,
`helmet-hold.osf.json`, `helmet_equip.af`, `helmet_unequip.af`, and the
`SuitProtocol_OSFBridge` scripts. The deployment target performs that cleanup.
The current scene file is `OSF/SuitProtocol/suitprotocol.osf.json`.

The native Settings schema is `SFSE/Plugins/OSF/Settings/schemas/osf.suit-protocol.json`.
OSF Settings owns saved values and bindings. `SFSE/Plugins/SuitProtocol/settings.json`
contains only load-time integration and profile paths. Deployment preserves an
existing `profiles.json`. Old profiles need the sample's missing `handoffAttachment`,
`handoffHoldMs`, and `handoffSettleMs` merged into their `default` block while
retaining tuned final stow transforms. Otherwise the old immediate hip placement
is used instead of the authored overlap and settle.

Profiles support hot reload and per-form overrides. Broad helmet fitting, ARMA
model loading, instance materials, flashlight intent, and first-person presentation
remain future work. Converted animation and sound credits are in `THIRD_PARTY.md`.

## Build and deploy

Use XMake, C++23/MSVC, and CommonLibSF beside the project or its ARCHIVE parent,
or set `COMMONLIBSF_PATH`.

```powershell
xmake f -y -c -m releasedbg -o build/revival
xmake build -y 'Suit Protocol'
xmake build -y suit-protocol-test
xmake run suit-protocol-test
# Close Starfield first. XSE_SF_MODS_PATH selects the MO2 mods root.
xmake build -y suit-protocol-deploy
```

Building alone does not deploy. Deployment verifies copied bytes and preserves
the existing profile and mod-manager metadata. Packaging is documented in
`packaging/README.md`; these commands do not publish a release.

## Diagnostics

Console equivalents (close the console to let queued gameplay work run):

```text
cgf "SuitProtocolNative.ToggleManual"
cgf "SuitProtocolNative.ToggleHelmetHold"
cgf "SuitProtocolNative.DebugDumpProtocol"
cgf "SuitProtocolNative.DebugDumpHelmet"
cgf "SuitProtocolNative.DebugDumpPerf"
cgf "SuitProtocolNative.ForceReconciliation"
```

Logs are in the Windows Documents folder under `My Games/Starfield/SFSE/Logs`.
Use the [acceptance checklist](docs/PLAN-helmet-route.md) and
[current status](docs/IMPLEMENTATION_STATUS.md) to distinguish offline checks
from in-game proof. The player fantasy and roadmap are in
[docs/DESIGN.md](docs/DESIGN.md).

## License

GPL-3.0-or-later. Dependency license terms and exceptions are in `THIRD_PARTY.md`.
