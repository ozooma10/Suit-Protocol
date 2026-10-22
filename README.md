# Suit Protocol

Suit Protocol animates a helmet between head, hand, and hip while the real helmet
stays equipped. Version 0.2.0 revives the prototype on current OSF Animation scenes
and OSF Settings. Built-in alignment covers 19 verified model pairs in third
person. Targeted native-harness checks and captures are recorded in
[current status](docs/IMPLEMENTATION_STATUS.md), with their coverage and limits.

## Requirements

- Starfield 1.16.244.0, matching SFSE, and Address Library.
- OSF Animation 1.5.0+: Scene API 1.3, Engine Services API 3.0, and Persistence API 1.0.
- OSF Settings 1.1.2+ for the menu and native hotkeys.

Suit Protocol no longer calls OSF UI, Studio Link, or Animation's removed overlay
API. The five `suitprotocol.route.helmet.*` identifiers are ordinary scene IDs.
SDK provenance is recorded in `sdk-lock.json`.

## Automatic mode (default)

Automatic is the shipped default. Starfield already decides when a helmet is
shown: it hides it in breathable areas and shows it again outside, as an
instant swap. Automatic mode performs that same decision as motion. Keep
vanilla's automatic helmet hiding **enabled**; its preference and environment
rules determine the target state. Temporary animation overrides preserve that
preference, including across save/load.

- When vanilla hides the helmet in breathable air, the helmet comes off into
  the hand and goes to the hip. When vanilla shows it again, for example on the
  far side of a door to vacuum, the equip plays there.
- Motion only starts in a clean moment. It waits during combat (and a short
  post-combat calm), with a drawn weapon, while sprinting, jumping, using the
  jetpack, or swimming, in menus, loading, or dialogue, while seated or in a
  scripted scene, and while another OSF scene owns the player.
- If no clean moment arrives within **Wait for a clean moment** (5 seconds by
  default), the helmet uses the vanilla instant swap, silently. A failed scene
  does the same. The final worn state always matches vanilla.
  Activating a load door holds pending removal through departure, and door
  fades suspend the wait. The destination's decision then takes over; returning
  outside cancels the removal while keeping the helmet on.
- A state the helmet just reached by animation settles before automatic policy
  may reverse it, for **Settle after an animated change** (2 seconds by
  default). An abandoned approach to an exit therefore gets a pause before
  the return motion, and approaching the exit again
  during the settle cancels the return entirely. Your toggle, confirmed
  exposure, and an actual area change all ignore the settle; zero turns it off.
  An instant swap earns no settle, because there was no motion to undo.
- Automatic motion supports 19 verified ground/worn model pairs, covering
  49 surveyed base-game armor records. The native model selector resolves male
  and female worn meshes before matching the measured pair. Coverage also
  includes the existing Constellation fallback
  and explicit `profiles.json` entries. Mark I and other approximate fits remain
  excluded from the built-in table. Other helmets use the vanilla instant swap.
- The **Toggle helmet** hotkey is still an override. It countermands motion in
  progress, and your choice holds until vanilla makes a new decision after an
  area change. **Hold helmet briefly** remains a screenshot gesture.

Automatic mode also animates **one active human companion** wearing a supported
helmet. **Animate the active companion** controls this feature. The companion
uses their own breathable/hazard conditions, holds their equipped suit visible
while managed, and returns to vanilla outfit handling when waiting or dismissed.
Player hotkeys still control only the player. Shared automatic helmet motions in
breathable air start the companion at least two seconds after the player when
both are ready together. This includes putting helmets on before departure and
taking them off indoors. Actual exposure bypasses this delay.
See [companion behavior and validation](docs/COMPANION_IMPLEMENTATION.md).

Starting a conversation while the player or companion already holds a helmet
keeps that pose through dialogue. The existing scene resumes and stows the
helmet afterward. Dialogue still blocks new removal/equip motion; combat,
weapon draw, loading, equipment changes and release end the held pose normally.

## Manual mode

1. Enable the mod and dependencies in MO2 and start through SFSE. No ESM is needed.
2. In OSF Settings, choose **Suit Protocol**, set **Control mode** to **Manual**,
   and pick **Adaptive** or **Full** manual style. Bind **Toggle helmet**; both
   hotkeys start unbound.
3. Equip the vanilla Constellation helmet in a breathable area, holster your weapon,
   and use third person. Disable vanilla automatic helmet hiding for this test.
4. Toggle: head -> hand -> three-second pause -> hip. After stowing, toggle again:
   hip -> hand -> head. Press during the held pause to seal directly from the hand.
   **Hold helmet briefly** is an optional hip -> hand -> pause -> hip gesture.

In Manual mode confirmed exposure still seals immediately. A failed animated
manual unseal keeps the helmet visible; sealing retains its instant safety
fallback.

## Upgrading to Automatic

OSF Settings saves only the values you changed, and Suit Protocol respects them:

- **Control mode never changed:** you are now on Automatic.
- **Manual saved** (for example, you switched from Smart to Manual in 0.2.0): you
  stay on Manual. Choose **Automatic** under **Control mode** to switch.
- **Smart saved:** Smart's option id (`follow_game`) now means Automatic, so you
  are on Automatic.

Smart mode's own rules were retired because they could disagree with vanilla
about whether the helmet is worn: **Seal for combat**, **Unseal automatically
when safe**, and **Seal when exiting the ship**. Their saved values are ignored.
Combat is now a deferral instead, and **Post-combat seal hold** became
**Post-combat calm**, keeping its saved value. Sealing before ship exits returns
later as a separate roadmap step. **Wait for a clean moment** is new.

Head-contact clips use `upperBody`; held and hip motion use `rightArm`. This uses
the authored upper-body pose in place of the retired dynamic neck/head contact
override. Off-axis head looking needs visual acceptance.

Equipping now uses Lin's opening-cinematic helmet motion, with a 0.4-second
blend from pickup or held pose and the original lift/adjustment speed. The normal
toggle uses it automatically. Removal now uses the accepted trimmed, reversed
Lin motion, blending into the existing held/stow sequence. The current candidate
raises and tilts both helmet paths for rear-view clearance, with both hands
following the shell. Scalp hair fades out as the helmet seats and fades back in
during removal. Hair fading is the selected presentation after the morph trials;
the runtime no longer adds hair compression. Seated fit and interruption cleanup
are preserved, and the temporary hood stays off. All-angle hair clearance during
the transition still needs an in-game visual check.

## Installation and migration

Install the Data-root payload as a normal mod. Remove old `suitprotocol.routes.osf.json`,
`helmet-hold.osf.json`, `helmet_equip.af`, `helmet_unequip.af`, and the
`SuitProtocol_OSFBridge` scripts. The deployment target performs that cleanup.
The current scene file is `OSF/SuitProtocol/suitprotocol.osf.json`.

The native Settings schema is `SFSE/Plugins/OSF/Settings/schemas/osf.suit-protocol.json`.
OSF Settings owns saved values and bindings. `SFSE/Plugins/SuitProtocol/settings.json`
contains only load-time integration and profile paths. Deployment preserves an
existing `profiles.json`. The retired `integration.hideHelmetActorValue` key is
ignored and reported at startup; the verified vanilla condition fixes that value
to form `000B120B`. Old profiles need the shipped `profiles.json` values for missing `handoffAttachment`,
`handoffHoldMs`, and `handoffSettleMs` merged into their `default` block while
retaining tuned final stow transforms. Otherwise the old immediate hip placement
is used instead of the authored overlap and settle.

Profiles support per-form overrides. Built-in alignment selects both ground
and worn model paths, then applies the same correction to the scene prop and
inherited hip/handoff placement. Explicit per-form hip placements remain final
user overrides. `integrated` and `unsupported` profiles veto built-in fitting.
The five built-in scenes apply the model correction at every attachment cue.
Scene IDs are no longer configurable; old scene-setting keys are ignored and
reported at startup. The legacy `Quick` API value remains an alias for full timing.
See [model alignment](docs/HELMET_MODEL_ALIGNMENT.md) for coverage and limitations.

The current [hip placement candidate](docs/HELMET_HIP_PLACEMENT.md) tucks the
helmet against the rear-right belt with slight suit overlap. Pickup and release
meet the same resting pose, and release transfers the actual visible prop pose
before a small settle. Upgrading also requires the new default profile values;
ordinary deployment preserves the installed profile. Fresh visual acceptance
of this placement and motion is pending.

For live fitting, opt into
`proxy.profilesHotReload` in `settings.json`; it is off by default to avoid
periodic file reads during play. Matched helmet clones retain the equipped
variant's materials. Distinct unmeasured female meshes, approximate/custom model
fitting, broader OMOD skin coverage, flashlight intent and first-person
presentation remain future work. See [female helmet validation](docs/FEMALE_HELMET_VALIDATION.md)
for the model-selection and stowed-visibility follow-up. Converted animation and
sound credits are in `THIRD_PARTY.md`.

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

The [companion diagnostic API](docs/COMPANION_IMPLEMENTATION.md) supports explicit
actor binding and independent manual requests alongside automatic discovery.
The [handoff retest](docs/COMPANION_APPAREL.md) records Sarah's indoor
helmet, sampled removal/replacement transitions and actor isolation/recovery.
[Anticipatory sealing](docs/DEPARTURE_SEALING.md) begins sealing both actors when
the player walks up to a nearby exit whose destination is a confirmed exposed
exterior. No aiming or targeting is needed. It requires a clear line to the door
and sustained movement into the doorway; passing alongside it does not qualify.
Standing still does not arm an approach, looking around does not cancel it,
and turning your movement away withdraws it.
Vanilla [cycling airlocks](docs/AIRLOCK_CYCLES.md) instead use an outward-cycle
activation while the player occupies the chamber. The helmet stays sealed
through the cycle and normal removal resumes after confirmed breathable return.
Cockpit **Exit Ship** uses an instant seal during travel when the landed
destination is confirmed exposed. Sitting and **Get Up** do not trigger it.
A following companion from the same cabin seals on exposed arrival during the
fade; companions waiting inside are unaffected. Breathable landings and docked
station exits keep ordinary helmet behavior.
**Seal before leaving for vacuum** turns the
feature off. Travel is never delayed; unknown destinations retain ordinary policy.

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
Use the [acceptance checklist](docs/ACCEPTANCE.md) and
[current status](docs/IMPLEMENTATION_STATUS.md) to distinguish offline checks
from in-game proof. The player fantasy and roadmap are in
[docs/DESIGN.md](docs/DESIGN.md).

## License

GPL-3.0-or-later. Dependency license terms and exceptions are in `THIRD_PARTY.md`.
