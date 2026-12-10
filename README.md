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

- [Starfield Script Extender (SFSE)](https://www.nexusmods.com/starfield/mods/106)
- [Address Library for SFSE Plugins](https://www.nexusmods.com/starfield/mods/3256)
- [OSF Animation](https://www.nexusmods.com/starfield/mods/17457) 2.0.0 or newer
- [OSF Settings](https://www.nexusmods.com/starfield/mods/18326) 1.2.0 or newer

## Getting started

1. Install with MO2 or Vortex and launch through SFSE.
2. Keep Starfield's **Hide helmet in breathable areas** option on.
3. Wear a helmet, holster your weapon, and walk through an airlock.

## Settings

Open **Mod Settings > Suit Protocol** from the pause menu.

| Setting | Options |
| --- | --- |
| **Helmet mode** | Automatic (default) or Manual |
| **Companion helmets** | On (default) or off |
| **Stowed helmet** | Belt clip (default), Tucked, or Hidden |
| **Toggle helmet** | Hotkey, unbound by default |
| **Carry helmet** | Hotkey, unbound by default |

- **Automatic** animates whenever Starfield would show or hide your helmet.
  **Toggle helmet** works as an override.
- **Manual** leaves the helmet to you: press **Toggle helmet** in breathable air to take it off or put it back on. Press again mid-animation to reverse it.
- **Carry helmet** moves the stowed helmet from your hip to under your arm. Press it again to stow it, or press **Toggle helmet** to put it straight on.

## Good to know

- The helmet goes on when you are exposed, in either mode. Automatic mode also seals before an airlock cycles or you exit your ship into vacuum.
- Followers copy your **Toggle helmet**. **Carry helmet** is player-only.
- A helmet you are holding stays in your hand through dialogue and Photo Mode.
- Suits with a built-in helmet (Starborn, Apollo, Heavy Miner Powered Rig, and similar) or helmets without ground models are ignored.
- If Starfield is hiding your spacesuit in a settlement, the helmet is hidden with it.
- Crew assigned only to a ship or outpost keep their normal outfits.

## Custom helmet fits

Helmet mod authors can ship their own hand grip and carry fit as a JSON file in `Data/SFSE/Plugins/SuitProtocol/HelmetGrips/`. See the [Helmet Studio guide](docs/HELMET_GRIPS.md).

To change the hip placement yourself, copy `profiles.example.json` to `profiles.json` in `Data/SFSE/Plugins/SuitProtocol/` and restart the game.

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

Needs XMake, MSVC (C++23), and CommonLibSF beside the project or at
`COMMONLIBSF_PATH`. Compile the Papyrus scripts into `dist/Scripts` first; see
the [Papyrus build instructions](docs/DEVELOPMENT.md#papyrus-compilation).

```powershell
xmake f -y -c -m releasedbg -o build/revival
xmake build -y 'Suit Protocol'
xmake build -y suit-protocol-test
xmake run suit-protocol-test
# Close Starfield first. XSE_SF_MODS_PATH selects the MO2 mods root.
xmake build -y suit-protocol-deploy
```

`pwsh -NoProfile -File tools/Test-SuitProtocol.ps1` runs the full offline check.

More detail:
[development notes](docs/DEVELOPMENT.md) ·
[design](docs/DESIGN.md) ·
[current status](docs/IMPLEMENTATION_STATUS.md) ·
[companions](docs/COMPANION_IMPLEMENTATION.md) ·
[airlocks](docs/AIRLOCK_CYCLES.md) ·
[modded helmet fitting](docs/MODDED_HELMETS.md) ·
[tests](test/README.md) ·
[packaging](packaging/README.md)

## License

GPL-3.0-or-later. Animation and sound credits are in
[THIRD_PARTY.md](THIRD_PARTY.md).
