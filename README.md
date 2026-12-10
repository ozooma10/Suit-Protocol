# Suit Protocol

Suit Protocol animates a helmet between head, hand, and hip while the real helmet
stays equipped. This unreleased mod uses OSF Animation scenes and OSF Settings. Third-person alignment includes 19 native model pairs and nine additional pairs shipped in the reviewed vanilla fit catalog. The [vanilla helmet review](docs/VANILLA_HELMET_FITS.md) lists the body-specific carry checks. Targeted native-harness checks and captures are recorded in
[current status](docs/IMPLEMENTATION_STATUS.md), with their coverage and limits.

Helmet removal plays one shared animation with 57 mesh-specific grip presets.
Helmet Studio lets authors fit the hands at frame 62 and the carried helmet
in hand or on the hip. One exported JSON supplies both fits for Automatic mode. See the
[Helmet Studio author guide](docs/HELMET_GRIPS.md).

## Requirements

- Starfield 1.16.244.0, matching SFSE, and Address Library.
- OSF Animation 2.0.0+: Scene API 2.0, Engine Services API 1.0, and Persistence API 1.0.
- Fitted removal grips require an OSF Animation build that exports `OSF_RegisterClipPoseV1`.
- OSF Settings 1.2.0+ for the menu, native hotkeys, and OSF Animation 2.0.0.

The `suitprotocol.route.helmet.*` identifiers are ordinary scene IDs.
SDK provenance is recorded in `sdk-lock.json`.

## Settings

OSF Settings > Suit Protocol has five controls under **General**:

- **Helmet mode:** Automatic (default) or Manual.
- **Companion helmets:** include all eligible active followers in Automatic or Manual mode.
- **Stowed helmet:** Belt clip (default, belt carabiner with physics), Tucked (classic tucked hip placement), or Hidden.
- **Toggle helmet:** an optional player override, unbound by default.
- **Carry helmet:** an optional player carry toggle, unbound by default.

Everything else is automatic: helmet changes animate at normal speed when the
moment permits, with an instant fallback when needed. Automatic mode seals
for an airlock cycle or cockpit exit into confirmed vacuum, and manual removal
is blocked in confirmed exposed air. The real helmet stays equipped and its protection and stats are
unchanged. There is no Advanced group or animation-style setting.

Helmet equips vary between Lin and Heller's motions, each playing its original
helmet-equip sound synchronized to the lift and adjustment. Held pauses use the
original helmet hold. Player and companion equip choices coordinate to avoid
matching nearby performances. See [motion variations](docs/MOTION_VARIATIONS.md)
for the authored clips and validation limits.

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
- After 5 seconds without a clean moment, the player's helmet and a companion
  putting on a helmet use the vanilla instant swap. A companion taking off a
  supported helmet keeps it on until ready to animate. A failed scene uses
  the vanilla swap.
  Activating a load door holds pending removal through departure, and door
  fades suspend the wait. The destination's decision then takes over; returning
  outside cancels the removal while keeping the helmet on.
- A state the helmet just reached by animation settles before automatic policy
  may reverse it, for 2 seconds. Your toggle, confirmed
  exposure, and an actual area change all ignore the settle.
  An instant swap earns no settle, because there was no motion to undo.
- The 19 native ground/worn model pairs cover 49 surveyed base-game armor records.
  The shipped fit catalog adds nine reviewed pairs, including Mark I and helmets from official add-ons.
  Automatic mode resolves the worn meshes for the actor’s body before selecting a fit.
  Explicit `profiles.json` entries can also provide fitted placement. Other standalone helmets still animate:
  unmatched ground models automatically center their centroid if offset from Constellation's reference origin,
  size their hand grip from their ground NIF's LOD0 `.mesh` side/crown profile (or `BSGeometry` bounds),
  and nudge wide/deep shells slightly rear-right at the hip to clear the resting glove and thigh.
  Distinct female worn meshes without a dedicated profile fall back to the armor's male preset with female clearance.
  Excluded helmets and storage-case ground models use the vanilla instant swap.
  Integrated suits are left to Starfield entirely.
- The **Toggle helmet** hotkey is still an override. It countermands motion in
  progress, and your choice holds until vanilla makes a new decision after an
  area change (a door, boarding a ship, or a load). Walking across open ground
  keeps it. **Carry helmet** toggles holding your stowed helmet under your arm
  while walking, idling, or talking until you press it again, draw a weapon, or
  seal up.

With **Companion helmets** enabled, Automatic mode animates **each active human
follower wearing a supported helmet**. This includes companions and crew recruited
through The Gang's All Here and other mods that use Starfield's active follower
roster. Crew assigned only to a ship or outpost keep their normal outfits. Each follower
uses their own breathable/hazard conditions, holds their equipped suit visible
while managed, and returns to vanilla outfit handling when waiting or dismissed.
In Automatic mode, your **Toggle helmet** override mirrors to active followers in
the same area, while **Carry helmet** remains a player-only toggle. Shared automatic helmet motions in
breathable air start the companion at least two seconds after the player when
both are ready together. This includes sealing for an airlock cycle and
taking helmets off indoors. Actual exposure bypasses this delay.
See [companion behavior and validation](docs/COMPANION_IMPLEMENTATION.md).

Starting a conversation while the player or companion already holds a helmet
keeps that pose through dialogue. The existing scene resumes afterward. Opening
Photo Mode likewise freezes active third-person helmet motions and carried
poses for the player and companions until Photo Mode closes. Dialogue and Photo
Mode still block new removal/equip motion; combat, weapon draw, loading,
equipment changes and release end the held pose normally.

## First-person helmet animations

Equip a standalone helmet, switch to first person, and holster your weapon (no
extra plugin ESM is required). You can keep walking, sneaking and looking around
while it plays. In breathable air, use **Toggle helmet** in Manual mode to take
the helmet off or put it back on. Removing it takes about four seconds and
putting it on takes about five. Toggle again to cancel or reverse the motion.
Automatic mode uses the same animations when an eligible helmet change starts in
first person. Both directions play the third-person helmet sounds, retimed to
the first-person hands.

Playback runs directly through OSF Animation's native first-person scenes
(`suitprotocol.helmet_1p_equip` and `suitprotocol.helmet_1p_remove`) with live
in-memory `OSF_RegisterClipPoseV1` grip adjustment—no placeholder slot files and
no runtime disk writes. The hands use the equipped helmet's third-person grip
for both directions. The wrists stay locked to the grounded contact points in
carried-helmet space as the shell turns, and the fingers keep the preset's curl
throughout the two-handed lift. Installed Helmet Studio grips, carried
alignment, item material swaps, and automatic runtime sizing/centering for
unmatched helmets also apply in first person.

## Manual mode

1. Enable the mod and dependencies in MO2 and start through SFSE.
   Integrated suits, whose helmet is part of the suit itself (Starborn, Apollo, Heavy Miner
   Powered Rig, Monster Costume, the Terran robot outfits and any modded helmet that also
   carries the spacesuit body keyword), use Starfield's own visibility in both modes.
   Suit Protocol skips helmet removal, equipping, carrying and stowing while you wear one.
   The same applies while Starfield is not drawing a spacesuit on you: none is equipped,
   or **Hide spacesuit in settlements** has swapped it for your outfit. Starfield hides the
   helmet too, so the player's helmet is not carried or stowed until the suit is visible again.
2. In OSF Settings, choose **Suit Protocol**, set **Helmet mode** to **Manual**,
   and bind **Toggle helmet**. Both hotkeys start unbound.
3. Equip the vanilla Constellation helmet in a breathable area, holster your weapon,
   and use third person. Disable vanilla automatic helmet hiding for this test.
4. Toggle: head -> hand -> three-second pause -> hip. After stowing, toggle again:
   hip -> hand -> head. Press during the held pause to seal directly from the hand.
   **Carry helmet** toggles hip -> hand carry until pressed again (animating back
   to the hip), interrupted by combat/weapon draw/furniture, or sealed directly
   from the hand.

With **Companion helmets** enabled, each active human follower follows **Toggle
helmet** with their own supported helmet. They normally start 0.35–0.9 seconds
after you. Toggling again reverses or cancels their first action. Each actor
must be safe to remove their helmet. **Carry helmet** is a player toggle.

In Manual mode confirmed exposure still seals, using the same animated equip as
Automatic mode: it waits for a clean moment and takes the instant swap after
5 seconds. The real helmet stays equipped throughout, so the wait costs no
protection. A failed animated manual unseal keeps the helmet visible.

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
OSF Settings owns saved values and bindings. The hip placement is built in. To
override it, copy `SFSE/Plugins/SuitProtocol/profiles.example.json` to
`profiles.json` beside it; no `profiles.json` ships, so deployment never touches
yours. Use `stowAttachment` for the hip placement, which pickup and release also
use, plus `handoffHoldMs` and `handoffSettleMs` for the overlap and settle after
release. Optional fit catalogs are read from `SFSE/Plugins/SuitProtocol/HelmetFits/`;
there is no other settings file.

Profiles support per-form overrides. Built-in alignment selects both ground
and worn model paths, then applies the same correction to the scene prop and
inherited hip placement. Explicit per-form hip placements remain final
user overrides. `"profile": "unsupported"` vetoes built-in fitting.
The five built-in scenes apply the model correction at every attachment cue.
Scene IDs and vanilla actor-value IDs are built in.
See [model alignment](docs/HELMET_MODEL_ALIGNMENT.md) for coverage and limitations.

The current [hip placement candidate](docs/archive/HELMET_HIP_PLACEMENT.md) tucks the
helmet against the rear-right belt with slight suit overlap. Inherited hip placements
automatically add a small rear-right clearance nudge for shells wider or deeper than
Constellation; explicit per-form entries in `profiles.json` are left untouched. Pickup
and release meet the same resting pose, and release transfers the actual visible prop
pose before a small settle. Fresh visual acceptance of this placement and motion is pending.

Profiles are read once at startup. Matched helmet clones retain the equipped
variant's materials. Broader OMOD skin coverage remains future work; distinct unmeasured female meshes now fall back to the armor's male preset with female clearance, and unmatched custom models receive automatic centroid centering and parametric grip sizing. See [female helmet validation](docs/archive/FEMALE_HELMET_VALIDATION.md)
for the model-selection and stowed-visibility follow-up. Converted animation and
sound credits are in `THIRD_PARTY.md`.

## Build and deploy

Use XMake, C++23/MSVC, and CommonLibSF beside the project or its ARCHIVE parent,
or set `COMMONLIBSF_PATH`. Before deploying a clean checkout or a script change,
compile the gameplay scripts into `dist/Scripts` using the
[Papyrus build instructions](docs/DEVELOPMENT.md#papyrus-compilation).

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

Run `pwsh -NoProfile -File tools/Test-SuitProtocol.ps1` to check the release build, offline regressions and native performance budgets. The private game benchmark measures player and follower ticks and verifies which scenes actually ran. [Offline verification](test/README.md) · [In-game profiling](test/game/README.md#performance)

The [companion diagnostic API](docs/COMPANION_IMPLEMENTATION.md) supports explicit
actor binding and independent manual requests alongside automatic discovery.
The [handoff retest](docs/COMPANION_APPAREL.md) records Sarah's indoor
helmet, sampled removal/replacement transitions and actor isolation/recovery.
Vanilla [cycling airlocks](docs/AIRLOCK_CYCLES.md) start sealing on an
outward-cycle activation while the player occupies the chamber. The helmet stays sealed
through the cycle and normal removal resumes after confirmed breathable return.
Cockpit **Exit Ship** uses an instant seal during travel when the landed
destination is confirmed exposed. Sitting and **Get Up** do not trigger it.
A following companion from the same cabin seals on exposed arrival during the
fade; companions waiting inside are unaffected. Breathable landings and docked
station exits keep ordinary helmet behavior.
Both are built into Automatic mode. Travel is never delayed; unknown
destinations retain ordinary policy. Activating an accessible, delayed animated
load door whose teleport destination is confirmed exposed (such as the Cydonia
main gate or an airlock/temple load door whose opening animation lasts at least
0.75 s before fading) starts sealing while the door opens and settles an
in-progress seal onto the head when the travel fade begins; instant or fast
standard load doors (such as ship hatches and ordinary interior doors), locked
doors, and breathable or interior destinations retain ordinary policy.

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
