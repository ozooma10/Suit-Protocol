# Suit Protocol

Suit Protocol animates your helmet between your head, hand and hip in third
person. The real helmet stays equipped throughout, so you keep its protection
and stats. Each active human follower wearing a supported helmet can use the same
motions. This includes multi-follower parties recruited with The Gang's All Here.

## Install with Mod Organizer 2

1. Use Starfield 1.16.244.0 with the matching Starfield Script Extender (SFSE)
   and Address Library for SFSE Plugins. Install OSF Animation 2.0.0 or newer
   and OSF Settings 1.2.0 or newer, with their dependencies.
2. In MO2, choose **Install a new mod from an archive**, select the Suit Protocol
   ZIP and enable the mod and `SuitProtocolFirstPerson.esm` in the profile you play. Suits with a built-in helmet
   (Starborn, Apollo, Heavy Miner Powered Rig, Monster Costume, Terran robot outfits) use
   vanilla visibility in both modes. The helmet hotkeys skip these suits. While no spacesuit is
   drawn on you (none equipped, or hidden in a settlement), vanilla hides the helmet too and Suit Protocol waits.
3. Launch Starfield through SFSE in MO2. Equip a supported helmet, such as the
   Constellation helmet, and switch to third person.

Per-mesh hand grips require the OSF Animation build exposing `OSF_RegisterClipPoseV1`.
Install a helmet author's JSON under `Data/SFSE/Plugins/SuitProtocol/HelmetGrips/`.
Helmet Studio can adjust the contact pose live and export a profile for your mod.

## Try the Cydonia doorway

Under **OSF Settings → Suit Protocol → General**, set **Helmet control** to
**Automatic** and enable **Animate companion** and **Show helmet on hip**.
These are the defaults for a fresh install. Enable Starfield's option to hide
your helmet in breathable areas. Bring a human companion wearing a supported
helmet and holster your weapon.

Walk out of Cydonia through the exit to Mars. You and your companion put on
your helmets on the far side of the door. Walk back inside and keep your
companion in view to see the helmet come off and settle on their hip.
If your companion is still catching up, has a weapon drawn, or is using
furniture, they keep the helmet on until they can play the removal motion.

## Manual controls and helmet support

For direct control, set **Helmet control** to **Manual** and bind **Toggle
helmet**. Toggle in breathable air to remove or put on your helmet. With
**Animate companion** enabled, each active human follower follows your toggle
after a short, variable delay when their own conditions permit it. **Hold
helmet briefly** lets you pose with your own helmet. Both hotkeys start
unbound. Confirmed exposure forces the helmet on.

For first-person arm animations, equip a fitted standalone helmet.
In breathable air, stand still and upright, holster your weapon
and switch to first person. Taking the helmet off takes about four seconds.
Putting it on takes about five. Press **Toggle
helmet** again during the motion to cancel or reverse it. Automatic mode also uses the first-person
animations when the player meets those conditions. The hands carry your
equipped helmet with its material swaps. Both directions use its third-person
hand grip, including edits in an installed Helmet Studio profile. Helmets with
only a carried-model fit use the Constellation grip.

The 19 native model fits cover 49 surveyed base-game armor records. A bundled
catalog adds nine more model pairs tested in hand and on the hip on both player
bodies. In Automatic mode, helmets without a matching fit use the game's
instant visibility change. Drawing a weapon can interrupt a running motion.

Code licensing and asset credits are included in [LICENSE](LICENSE) and
[Third-party notices](THIRD_PARTY.md).

THIS MOD IS NOT MADE, GUARANTEED OR SUPPORTED BY ZENIMAX OR ITS AFFILIATES.
