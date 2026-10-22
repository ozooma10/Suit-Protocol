# Suit Protocol

Suit Protocol animates a helmet between head, hand, and hip while the real helmet
stays equipped. This unreleased mod uses OSF Animation scenes and OSF Settings. Built-in alignment covers 19 verified model pairs in third
person. Targeted native-harness checks and captures are recorded in
[current status](docs/IMPLEMENTATION_STATUS.md), with their coverage and limits.

## Requirements

- Starfield 1.16.244.0, matching SFSE, and Address Library.
- An OSF Animation build providing Scene API 1.6, Engine Services API 3.8,
  and Persistence API 1.0. Version 1.5.0 alone does not establish these services;
  the verified SDK snapshot is `04923633` (see `sdk-lock.json`).
- OSF Settings 1.1.2+ for the menu and native hotkeys.

The five `suitprotocol.route.helmet.*` identifiers are ordinary scene IDs.
SDK provenance is recorded in `sdk-lock.json`.

First-person equip and unequip now pair committed seal/release contacts with a
brief, faint cool-colour pulse: 0.35 seconds on equip, 0.28 seconds on removal.
Removal also has a short release tail. The same action cues cover the instant
fallback when presentation is available. Nothing repeats while sealed; there is
no overlay, blur, fog, camera movement or FOV change. Companion contacts remain
listener-relative. The candidate passed scoped private in-game checks; broader
readability and perceptual acceptance still gate release. See
[validation](docs/FIRST_PERSON_VALIDATION.md).

## Settings

OSF Settings > Suit Protocol has five controls under **General**:

- **Helmet control:** Automatic (default) or Manual.
- **Animate companion:** include one active human companion in Automatic mode.
- **Show helmet on hip:** show the removed helmet at the hip.
- **Toggle helmet:** an optional player override, unbound by default.
- **Hold helmet briefly:** an optional photo gesture, unbound by default.

Everything else is automatic: helmet changes animate at normal speed when the
moment permits, with an instant fallback when needed. Automatic mode prepares
for confirmed airless departures, and manual removal is blocked in confirmed
exposed air. The real helmet stays equipped and its protection and stats are
unchanged. There is no Advanced group or animation-style setting.

Timing is built in: a 5-second animation wait, 4-second post-combat calm,
2-second settle after animated changes, 0.6-second breathable dwell, and
0.25-second transition cooldown. There are no timing sliders. The animation
wait can end in an instant swap before a separate delay completes.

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
- If no clean moment arrives within 5 seconds,
  the helmet uses the vanilla instant swap with contact effects when available. A failed scene
  does the same. The final worn state always matches vanilla.
  Activating a load door holds pending removal through departure, and door
  fades suspend the wait. The destination's decision then takes over; returning
  outside cancels the removal while keeping the helmet on.
- A state the helmet just reached by animation settles before automatic policy
  may reverse it, for 2 seconds. An abandoned approach to an exit gets a pause before
  the return motion, and approaching the exit again
  during the settle cancels the return entirely. Your toggle, confirmed
  exposure, and an actual area change all ignore the settle.
  An instant swap earns no settle, because there was no motion to undo.
- Automatic motion supports 19 verified ground/worn model pairs, covering
  49 surveyed base-game armor records. The native model selector resolves male
  and female worn meshes before matching the measured pair. Explicit `profiles.json` entries
  can also provide fitted placement. Mark I and other approximate fits remain
  excluded from the built-in table. Other helmets use the vanilla instant swap.
- The **Toggle helmet** hotkey is still an override. It countermands motion in
  progress, and your choice holds until vanilla makes a new decision after an
  area change. **Hold helmet briefly** remains a screenshot gesture.

Automatic mode also animates **one active human companion** wearing a supported
helmet. **Animate companion** controls this feature. The companion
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
2. In OSF Settings, choose **Suit Protocol**, set **Helmet control** to **Manual**,
   and bind **Toggle helmet**. Both hotkeys start unbound.
3. Equip the vanilla Constellation helmet in a breathable area, holster your weapon,
   and use third person. Disable vanilla automatic helmet hiding for this test.
4. Toggle: head -> hand -> three-second pause -> hip. After stowing, toggle again:
   hip -> hand -> head. Press during the held pause to seal directly from the hand.
   **Hold helmet briefly** is an optional hip -> hand -> pause -> hip gesture.

In Manual mode confirmed exposure still seals immediately. A failed animated
manual unseal keeps the helmet visible; sealing retains its instant safety
fallback.

The mod supports its current settings, profile layout, script API, and save
record formats. Development builds have no upgrade or migration layer.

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

## Installation

Install the Data-root payload as a normal mod. The scene file is
`OSF/SuitProtocol/suitprotocol.osf.json`.

The native Settings schema is `SFSE/Plugins/OSF/Settings/schemas/osf.suit-protocol.json`.
OSF Settings owns saved values and bindings. `SFSE/Plugins/SuitProtocol/settings.json`
contains only load-time profile and fit-catalog options. Deployment preserves
an existing `profiles.json`. Use `stowAttachment` and `handoffAttachment` for
placement, plus `handoffHoldMs` and `handoffSettleMs` for the authored overlap
and settle. The shipped profile supplies the default values.

Profiles support per-form overrides. Built-in alignment selects both ground
and worn model paths, then applies the same correction to the scene prop and
inherited hip/handoff placement. Explicit per-form hip placements remain final
user overrides. `integrated` and `unsupported` profiles veto built-in fitting.
The five built-in scenes apply the model correction at every attachment cue.
Scene IDs and vanilla actor-value IDs are built in.
See [model alignment](docs/HELMET_MODEL_ALIGNMENT.md) for coverage and limitations.

The current [hip placement candidate](docs/HELMET_HIP_PLACEMENT.md) tucks the
helmet against the rear-right belt with slight suit overlap. Pickup and release
meet the same resting pose, and release transfers the actual visible prop pose
before a small settle. Fresh visual acceptance of this placement and motion
is pending.

For live fitting, opt into
`proxy.profilesHotReload` in `settings.json`; it is off by default to avoid
periodic file reads during play. Matched helmet clones retain the equipped
variant's materials. Distinct unmeasured female meshes, approximate/custom model
fitting, broader OMOD skin coverage, flashlight intent and first-person
arm animation remain future work. See [female helmet validation](docs/FEMALE_HELMET_VALIDATION.md)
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
Departure preparation is built into Automatic mode. Travel is never delayed;
unknown destinations retain ordinary policy.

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
