# Suit Protocol

Animated helmets for you and your followers in Starfield.

Suit Protocol automatically removes your helmet when you enter breathable air, and will equip it before you enter into space.

**Work in progress.** Please report anything broken.

## Features

- **Third and first person.**
- **Followers.** Every active human follower takes their helmet off and puts it on a moment after you do.
- **Automatic or Manual.** Automatic follows the game's own helmet hiding. Manual toggled by hotkey.
- **Helmet stowed on your hip.** On a belt clip with physics, tucked against the hip, or hidden.
- **Carry helmet.** Hotkey to carry helmet under arm.
- **Modded helmets.** Vanilla helmets are fitted by hand. Other standalone helmets are fitted automatically.
- **Helmet skins.** Workbench skins carry over to the animation and belt when the skin covers the model being carried. The fit editor uses the dropped model.

## Requirements

- Starfield 1.16.244.0 (Steam)
- [Starfield Script Extender (SFSE)](https://www.nexusmods.com/starfield/mods/106)
- [Address Library for SFSE Plugins](https://www.nexusmods.com/starfield/mods/3256)
- [OSF Animation](https://www.nexusmods.com/starfield/mods/17457) 2.1.0 or newer
- [OSF Settings](https://www.nexusmods.com/starfield/mods/18326) 1.3.1 or newer

## Getting started

1. Install with MO2 or Vortex and launch through SFSE.
2. Wear a spacesuit and helmet, holster your weapon, and walk through an airlock.

## Settings

Open **Mod Settings > Suit Protocol** from the pause menu.

| Setting | Options |
| --- | --- |
| **Helmet mode** | Automatic (default) or Manual |
| **Companion helmets** | On (default) or off |
| **Stowed helmet** | Belt clip (default), Tucked, or Hidden |
| **Toggle helmet** | Hotkey, unbound by default |
| **Carry helmet** | Hotkey, unbound by default |

### Helmet fit

On Steam 1.16.244, equip a spacesuit and set **Stowed helmet** to **Belt clip** or **Tucked**. Under **Hip position**, select **Open** beside **Helmet Fit Editor**. You can also open the editor from Home in OSF Settings. Settings closes and Suit Protocol opens its own paused menu. If you have no separate helmet equipped, the picker opens automatically.

- Select the helmet thumbnail to browse your inventory. Choose a helmet to preview it on the suit without changing your equipment. Scroll or press X/Y to turn pages.
- Drag the ring to change **Horizontal position** and **Height**. Drag elsewhere to rotate and scroll to zoom.
- On a controller, move the ring with the right stick. Use LB/RB to rotate, X to zoom out and Y to zoom in.
- Use Up/Down on the keyboard or D-pad to select a row. Left/Right adjusts position by 1 mm, up to 500 mm in either direction. Increase **Suit clearance** to move the helmet away from the suit.
- In **Belt clip** mode, choose **Left** or **Right** under **Clip side** to mirror the hook, helmet and position adjustments together. If you previously moved the helmet across your body by hand, undo that offset first.
- **Clip angle** turns the hook and helmet together around the belt attachment in 1° steps from −180° to +180°. Existing fits start at **Right** and **0°**.
- **Helmet tilt** tips the helmet up and away from the suit, or down and in, in 1° steps from −90° to +90°. The hook stays where it is. Raise it if the helmet clips into the suit below the belt.
- **Tucked** uses only the position adjustments.

In third person, you and your companions use the hand on the clip side to pick up, carry and stow the helmet. Changing sides also mirrors the motion of putting the helmet on and taking it off. First-person animations stay the same. Large position or angle adjustments can put the hook beyond the hand's reach.

**Save as suit default** applies to every helmet on that suit unless you saved a separate fit with **Save for this suit and helmet**. Remove a saved fit to see the next applicable fit. Save or discard changes before switching helmets. Back closes the picker. Back from the editor discards unsaved changes and returns to gameplay.

Suit Protocol includes base fits for selected vanilla suits and helmet combinations. They use the original meshes. Body shape, movement and mesh replacers can change the fit.

Fits apply to matching gear on you and your companions across saves. The editor writes only your changes to `Documents/My Games/Starfield/SFSE/SuitProtocol/HipFits_Custom.json`. If that file is missing, it reads your old `HipFits.json` in the same folder and carries those fits forward on the next save.

Your helmet fit takes priority over your suit default. Both override the included fits. If there's no matching fit, placement is automatic.

Under **Advanced**, **Show unowned helmets** lists other helmets after yours. Choose **Rebuild Thumbnail Cache** in the same settings group to open the gallery and refresh the images after a texture change. Cancel keeps completed thumbnails. Both Cancel and Done return to gameplay.

Thumbnails are generated locally as you browse. After half a second, Windows Graphics Capture reads the Starfield window and saves missing helmet tiles as 160×160 DDS files in `textures/SuitProtocol/HipThumbnails`. MO2 picks up new files on the next game launch. Helmets with instance data use live models so the picker shows their current skin. The picker also uses live models when capture is unavailable.

### Helmet controls

- **Automatic** animates whenever Starfield would show or hide your helmet.
  **Toggle helmet** works as an override.
- In **Manual** mode, press **Toggle helmet** in breathable air to take it off or put it back on. Press again mid-animation to reverse it. Reloading restores whether you wore or stowed the helmet when you saved. Older saves without that choice start with it on.
- **Toggle helmet** also works during conversations (with dialogue hotkey support in OSF Settings), and outside combat automatically holsters a drawn weapon, toggles the helmet, and draws the weapon again when finished.
- **Carry helmet** moves the stowed helmet from your hip to under your arm. Press it again to stow it, or press **Toggle helmet** to put it straight on.
- **Favorites** also toggles a favorited standalone helmet (keyboard quickkeys or controller D-pad): activating your equipped helmet takes it off onto your hip or puts it back on, and activating an unequipped helmet equips it and puts it on from your hip.

## Good to know

- The helmet goes on when you are exposed, in either mode. Automatic mode also seals early when you open an airlock or a slow door into vacuum. After other doors, such as leaving your ship, you arrive with it already on.
- Followers copy your **Toggle helmet**. **Carry helmet** is player-only.
- A helmet you are holding stays in your hand through dialogue and Photo Mode.
- Suits with a built-in helmet (Starborn, Apollo, Heavy Miner Powered Rig, and similar) are ignored.
- Suit Protocol normally uses the model you see when you drop a helmet. If a skin only changes the worn model, the dropped model can still show its original colors in your hand or on your belt.
- On Starfield 1.16.244, a standalone helmet with no dropped model can use a copy of its worn model in the animation and on the belt. It needs an identifiable shell bound to the head. If the mod can't isolate one, the helmet skips the animation and belt. Fit and attached neck trim can vary by helmet.
- If a mod pairs a vanilla helmet's dropped model with a different worn mesh, Suit Protocol automatically tries to use the worn shell in your hand and on your belt. This works for both Tachy Suit helmets. If the shell can't be isolated, the dropped model remains in use. The actual item you drop stays unchanged.
- During normal play Suit Protocol leaves spacesuit and helmet Actor Values alone. Followers animate while Starfield or your auto-hide mod shows their spacesuit.
- Crew assigned only to a ship or outpost keep their normal outfits.

## Custom helmet fits

For hip placement, copy just the entries you want to share from `HipFits_Custom.json`. Use `Data/SFSE/Plugins/SuitProtocol/HipFits/<mod-name>.json` so your pack can coexist with the included `HipFits.json` and other packs. The game loads the base first, then packs in filename order. Later files replace only matching entries. Restart the game to load updates.

Keys use the lowercase plugin name and six-digit uppercase local FormID. The empty helmet key sets the suit default. Each array gives horizontal position (along the waist), height and suit clearance in whole millimetres from −500 to +500.

When sharing a fit, copy its matching `clips` entry if present. Each entry sets `side` to `"left"` or `"right"` and `angle` to a whole number of degrees from −180 to +180. `tilt` is optional and takes −90 to +90, where positive tips the helmet away from the suit. A helmet-specific fit replaces the full suit default, including side, angle and tilt. Without a matching `clips` entry, the fit uses the right side with no angle or tilt.

```json
{
  "version": 1,
  "suits": {
    "starfield.esm|1E2B18": {
      "": [7, -2, 3],
      "starfield.esm|052792": [-3, 9, 12]
    }
  },
  "clips": {
    "starfield.esm|1E2B18": {
      "starfield.esm|052792": { "side": "left", "angle": -15, "tilt": 20 }
    }
  }
}
```

Helmet mod authors can ship their own hand grip and carry fit as a JSON file in `Data/SFSE/Plugins/SuitProtocol/HelmetGrips/`. See [fitting a helmet](docs/HELMET_GRIPS.md).

To author a base placement manually, copy `profiles.example.json` to `profiles.json` in `Data/SFSE/Plugins/SuitProtocol/` and restart the game.

## Script API

Other mods can read helmet state through `SuitProtocolNative`: `GetHelmetState`, `GetHelmetLocation` and
`IsHelmetOn`, for the player or a follower. The values are listed in `Scripts/Source/SuitProtocolNative.psc`.

## Troubleshooting

If a companion always wears a spacesuit and hides their helmet even in vacuum after an upgrade, stand within 3 m of them, away from other active human companions. Open **Advanced → Recover companion visibility** and confirm. Recovery uses that companion's saved settings when available. Without a record, it clears the forced suit and hidden helmet only when both overrides are on. Another mod may have set them intentionally.

Logs are in `Documents/My Games/Starfield/SFSE/Logs`. These console commands
help with a bug report (close the console afterwards so they can run):

```text
cgf "SuitProtocolNative.DebugDumpProtocol"
cgf "SuitProtocolNative.DebugDumpHelmet"
cgf "SuitProtocolNative.ForceReconciliation"
cgf "SuitProtocolNative.ToggleManual"
cgf "SuitProtocolNative.ToggleHelmetHold"
```

The last two are the same as the **Toggle helmet** and **Carry helmet** hotkeys.

## Building from source

Needs XMake, MSVC (C++23), Python 3.9+ and a Scaleform toolchain. To install the tools locally, run `pwsh "../OSF Settings/tools/setup.ps1"` from this directory. The menu build looks in `../OSF Settings/external` by default. For a standalone checkout, set `SUIT_SCALEFORM_TOOLS` to a directory containing `flex/` (Apache Flex 4.16.1 with playerglobal 10.3) and `temurin8/` (JDK 8).

Compile the Papyrus scripts into `dist/Scripts` first; see
the [Papyrus build instructions](docs/DEVELOPMENT.md#papyrus-compilation).

```powershell
git submodule update --init --recursive
xmake f -y -c -m releasedbg -o build/revival
xmake build -y 'Suit Protocol'
xmake test -y
# Close Starfield first. XSE_SF_MODS_PATH selects the MO2 mods root.
xmake build -y suit-protocol-deploy
```

`pwsh -NoProfile -File tools/Test-SuitProtocol.ps1` runs the full offline check.

More detail:
[how it works](docs/DEVELOPMENT.md) ·
[tests](test/README.md) ·
[profiling](docs/PROFILING.md) ·
[animations and sounds](authoring/README.md) ·
[packaging](packaging/README.md)

## License

GPL-3.0-or-later.

THIS MOD IS NOT MADE, GUARANTEED OR SUPPORTED BY ZENIMAX OR ITS AFFILIATES.
