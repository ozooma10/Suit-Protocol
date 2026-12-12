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

With the paired OSF Settings preview build on Steam 1.16.244, open **Hip position → Adjust hip fit**. Equip a spacesuit and a standalone helmet and select Belt clip or Tucked.

- Select the helmet thumbnail to browse your inventory. Choose a helmet to preview it on the suit without changing your equipment. Scroll or press X/Y to turn pages.
- Drag the ring to position the helmet. Drag elsewhere in the preview to rotate and scroll to zoom.
- Use the arrow keys or D-pad to select a row with up/down and adjust it with left/right in 1 mm steps. **Clearance** moves the helmet away from the suit.
- On a controller, use LB/RB to rotate, X to zoom out and Y to zoom in.

Thumbnails are generated locally as you browse, including for modded helmets. After a page settles for half a second, Windows Graphics Capture reads the Starfield window and saves only missing helmet tiles as 160×160 DDS files in `textures/SuitProtocol/HipThumbnails`. MO2 picks up new files on the next game launch. If capture is unavailable the picker keeps showing live models.

Under **Advanced**, **Show unowned helmets** adds other standalone helmets from the game and loaded mods after your own. It starts off. **Rebuild thumbnail cache** refreshes the helmets included by that setting, for example after installing a texture replacer. Cancelling keeps completed thumbnails. Neither option changes your equipment or saved fits.

**Save for this suit** fits current and future helmets on that suit. **Save for this pair only** keeps a separate correction. Removing a custom fit restores the next applicable fit. Save or discard edits before changing helmets. Back closes the picker. Leaving the editor drops unsaved edits.

Suit Protocol includes base fits for selected vanilla suits and helmet combinations. They use the original meshes. Body shape, movement and mesh replacers can change the fit.

Fits apply to matching gear on you and your companions across saves. The editor writes only your changes to `Documents/My Games/Starfield/SFSE/SuitProtocol/HipFits_Custom.json`. If that file is missing, it reads your old `HipFits.json` in the same folder and carries those fits forward on the next save.

Your pair fit wins, then your suit default, then the author's pair fit, then the author's suit default. Otherwise the fit is automatic. The three global offsets apply underneath all fits.

- **Automatic** animates whenever Starfield would show or hide your helmet.
  **Toggle helmet** works as an override.
- **Manual** leaves the helmet to you: press **Toggle helmet** in breathable air to take it off or put it back on. Press again mid-animation to reverse it.
- **Carry helmet** moves the stowed helmet from your hip to under your arm. Press it again to stow it, or press **Toggle helmet** to put it straight on.
- **Favorites** also toggles a favorited standalone helmet (keyboard quickkeys or controller D-pad): activating your equipped helmet takes it off onto your hip or puts it back on, and activating an unequipped helmet equips it and puts it on from your hip.

## Good to know

- The helmet goes on when you are exposed, in either mode. Automatic mode also seals early when you open an airlock or a slow door into vacuum. After other doors, such as leaving your ship, you arrive with it already on.
- Followers copy your **Toggle helmet**. **Carry helmet** is player-only.
- A helmet you are holding stays in your hand through dialogue and Photo Mode.
- Suits with a built-in helmet (Starborn, Apollo, Heavy Miner Powered Rig, and similar) or helmets without ground models are ignored.
- Suit Protocol never edits your spacesuit or helmet Actor Values. If Starfield or an auto-hide/companion spacesuit mod hides your spacesuit or a follower's spacesuit, Suit Protocol leaves them in their normal outfits and only animates followers while their spacesuit is already shown.
- Crew assigned only to a ship or outpost keep their normal outfits.

## Custom helmet fits

For hip placement, copy just the entries you want to share from `HipFits_Custom.json`. Use `Data/SFSE/Plugins/SuitProtocol/HipFits/<mod-name>.json` so your pack can coexist with the included `HipFits.json` and other packs. The game loads the base first, then packs in filename order. Later files replace only matching entries. Restart the game to load updates.

Keys use the lowercase plugin name and six-digit uppercase local FormID. The empty helmet key sets the suit default. Each array gives along-belt, height and clearance offsets in whole millimetres from −500 to +500.

```json
{
  "version": 1,
  "suits": {
    "starfield.esm|1E2B18": {
      "": [7, -2, 3],
      "starfield.esm|052792": [-3, 9, 12]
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

Logs are in `Documents/My Games/Starfield/SFSE/Logs`. These console commands
help with a bug report (close the console afterwards so they can run):

```text
cgf "SuitProtocolNative.DebugDumpProtocol"
cgf "SuitProtocolNative.DebugDumpHelmet"
cgf "SuitProtocolNative.DebugDumpPerf"
cgf "SuitProtocolNative.ForceReconciliation"
cgf "SuitProtocolNative.ToggleManual"
cgf "SuitProtocolNative.ToggleHelmetHold"
```

The last two are the same as the **Toggle helmet** and **Carry helmet** hotkeys.

## Building from source

Needs XMake and MSVC (C++23). Compile the Papyrus scripts into `dist/Scripts` first; see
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
