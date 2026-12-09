# Suit Protocol

Suit Protocol animates your helmet between your head, hand, and hip in both
third person and first person. The real helmet stays equipped throughout, so you
keep its protection and stats. Each active human follower wearing a standalone
helmet can use the same third-person motions, including multi-follower parties
recruited with The Gang's All Here.

## Install with Mod Organizer 2

1. Use Starfield 1.16.244.0 (Steam PC) with the matching Starfield Script
   Extender (SFSE) and Address Library for SFSE Plugins. Install OSF Animation
   2.0.0 or newer (with `OSF_RegisterClipPoseV1` for per-mesh hand grips) and
   OSF Settings 1.2.0 or newer, with their dependencies.
2. In MO2, choose **Install a new mod from an archive**, select the Suit
   Protocol ZIP, and enable the mod in the profile you play (no ESP/ESM plugin
   is required).
3. Launch Starfield through SFSE in MO2. Equip a standalone helmet, such as the
   Constellation helmet, and holster your weapon.

Suits with a built-in helmet (Starborn, Apollo, Heavy Miner Powered Rig, Monster
Costume, Terran robot outfits, and modded integrated suits) use vanilla
visibility in both modes, and the helmet hotkeys skip them. While no spacesuit
is drawn on you (none equipped, or hidden in a settlement), vanilla hides the
helmet too and Suit Protocol waits.

## Try the Cydonia doorway

Under **OSF Settings → Suit Protocol → General**, set **Helmet mode** to
**Automatic**, enable **Companion helmets**, and set **Stowed helmet** to
**Belt clip** (or **Tucked** / **Hidden**).
These are the defaults for a fresh install. Enable Starfield's option to hide
your helmet in breathable areas. Bring a human companion wearing a standalone
helmet and holster your weapon.

Walk out of Cydonia through the exit to Mars. You and your companion put on
your helmets on the far side of the door. Walk back inside and keep your
companion in view to see their helmet come off and settle on their hip. If your
companion is still catching up, has a weapon drawn, or is using furniture, they
keep the helmet on until they can play the removal motion.

## Manual controls and first-person animations

For direct control, set **Helmet mode** to **Manual** and bind **Toggle
helmet**. Toggle in breathable air to remove or put on your helmet. With
**Companion helmets** enabled, each active human follower follows your toggle
after a short, variable delay when their own conditions permit it (in Automatic
mode, your manual toggle override also mirrors to followers). **Carry helmet**
toggles holding your stowed helmet under your arm while walking, idling, or
talking—press it again to stow it back on your hip, or press **Toggle helmet**
to put it straight on from your hand. Opening Photo Mode freezes active
third-person helmet motions and carried poses for both you and your companions
until Photo Mode closes. Both hotkeys start unbound. Confirmed exposure forces
the helmet on.

First-person animations work in both Automatic and Manual mode whenever your
weapon is holstered and you are standing in first person. You can walk, sneak,
and look around while they play. Taking the helmet off takes about four seconds
and putting it on takes about five, with retimed helmet sounds. Press **Toggle
helmet** again during the motion to cancel or reverse it. The hands carry your
equipped helmet with its material swaps and matching third-person hand grip.

## Helmet support and custom grips

The 19 native model fits cover 49 surveyed base-game armor records, and the
bundled fit catalog adds nine more reviewed pairs (including Mark I and helmets
from official add-ons), paired with 57 bundled hand-grip presets.

Other standalone helmets—including modded helmets—still animate automatically:
unmatched ground models are auto-centered if offset from Constellation's
reference origin, their hand grip is sized from their ground mesh geometry,
distinct female meshes without a dedicated profile fall back to the armor's male
preset with female clearance, and wide or deep shells get a small rear-right hip
clearance nudge. Excluded helmets and storage-case ground models use the game's
instant visibility change. Drawing a weapon interrupts a running motion.

To fine-tune a custom helmet, install a Helmet Studio JSON profile under
`Data/SFSE/Plugins/SuitProtocol/HelmetGrips/`.

Code licensing and asset credits are included in [LICENSE](LICENSE) and
[Third-party notices](THIRD_PARTY.md).

THIS MOD IS NOT MADE, GUARANTEED OR SUPPORTED BY ZENIMAX OR ITS AFFILIATES.
