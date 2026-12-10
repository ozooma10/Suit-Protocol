#!/usr/bin/env python3
"""Generate and install Starfield console batch scripts (`bat sp_*`) for trailer capture.

Starfield loads console batch scripts live from the game root directory even while
the game is already running — no restart, no extra plugin, and no test harness needed.

Usage:
    python trailer/setup_shoot.py             # Generate in trailer/bat/ and install to Starfield root
    python trailer/setup_shoot.py --list      # Print the in-game console cheat sheet
    python trailer/setup_shoot.py --remove    # Remove installed sp_*.txt files from Starfield root
"""

from __future__ import annotations

import argparse
import os
import re
from pathlib import Path


TRAILER_DIR = Path(__file__).resolve().parent
LOCAL_BAT_DIR = TRAILER_DIR / "bat"
DEFAULT_GAME_ROOT = Path(r"C:\Program Files (x86)\Steam\steamapps\common\Starfield")


def detect_game_root() -> Path:
    env_dir = os.environ.get("STARFIELD_PATH")
    if env_dir:
        cand = Path(env_dir)
        if (cand / "Starfield.exe").is_file():
            return cand
    candidates = [
        DEFAULT_GAME_ROOT,
        Path(r"D:\SteamLibrary\steamapps\common\Starfield"),
        Path(r"E:\SteamLibrary\steamapps\common\Starfield"),
        Path(r"F:\SteamLibrary\steamapps\common\Starfield"),
    ]
    vdf = Path(r"C:\Program Files (x86)\Steam\steamapps\libraryfolders.vdf")
    if vdf.is_file():
        text = vdf.read_text(encoding="utf-8", errors="ignore")
        for match in re.findall(r'"path"\s+"([^"]+)"', text):
            lib = Path(match.replace("\\\\", "\\"))
            candidates.append(lib / "steamapps" / "common" / "Starfield")
    for cand in candidates:
        if (cand / "Starfield.exe").is_file():
            return cand
    return DEFAULT_GAME_ROOT

# Verified Starfield.esm Form IDs and cell EditorIDs
FORM = {
    "av_hide_helmet_breathable": "000B120B",
    "av_force_hide_helmet": "000B120D",
    "av_show_suit": "000A73F8",
    "av_force_hide_suit": "000B120E",
    "constellation_helmet": "001E2B17",
    "constellation_suit": "001E2B18",
    "constellation_pack": "001E2B19",
    "cydonia_suit": "0003B422",
    "cydonia_pack": "0003B423",
    "cydonia_helmet": "0003B424",
    "mark1_suit": "0001754D",
    "mark1_pack": "0001754E",
    "mark1_helmet": "0001754F",
    "ucmarine_suit": "00257805",
    "ucmarine_pack": "00257807",
    "ucmarine_helmet": "00257806",
    "deeprecon_helmet": "00169F54",
    # SFBGS050.esm armor (local IDs 019266-68, 08151D/23/24, 081761/67/68). The "03"
    # load-order prefix is what this official full master resolves to in-game
    # (observed in HelmetStudioView.log); if additem reports an unknown form, run
    # `help "ryujin stealth" 4 ARMO` and update the prefix here.
    "ryujin_suit": "03019266",
    "ryujin_pack": "03019267",
    "ryujin_helmet": "03019268",
    "tactical_suit": "0308151D",
    "tactical_pack": "03081523",
    "tactical_helmet": "03081524",
    "paa_suit": "03081761",
    "paa_pack": "03081768",
    "paa_helmet": "03081767",
    "sarah": "00005986",
    "sarah_suit": "002452A1",
    "sarah_pack": "00104631",
    "sarah_helmet": "00104632",
    "andreja": "000059A9",
    "andreja_suit": "0024529E",
    "door_cydonia_exit": "002B3BC7",
    "door_cydonia_entry": "002DC7E0",
    "luna_chamber": "00003DB4",
    "luna_inner_door": "00003DB5",
    "luna_outer_door": "00003DB2",
}

FOV = 70


def cam_baseline() -> list[str]:
    return [
        'cgf "Utility.SetINIBool" "bDisableAutoVanityMode:Camera" true',
        f"fov {FOV}",
        "sucsm 3",
    ]


def vanilla_av_baseline() -> list[str]:
    return [
        f"player.setav {FORM['av_hide_helmet_breathable']} 1",
        f"player.setav {FORM['av_force_hide_helmet']} 0",
        f"player.setav {FORM['av_show_suit']} 1",
        f"player.setav {FORM['av_force_hide_suit']} 0",
    ]


def equip_player_set(suit: str, pack: str, helmet: str) -> list[str]:
    return [
        f"player.additem {suit} 1",
        f"player.equipitem {suit}",
        f"player.additem {pack} 1",
        f"player.equipitem {pack}",
        f"player.additem {helmet} 1",
        f"player.equipitem {helmet}",
    ]


def osf_settings(mode: str, stowed: str = "clipped", companions: bool = True) -> list[str]:
    comp_val = "true" if companions else "false"
    return [
        f'cgf "OSFSettings.SetEnum" "osf.suit-protocol" "mode" "{mode}"',
        f'cgf "OSFSettings.SetEnum" "osf.suit-protocol" "proxy.mode" "{stowed}"',
        f'cgf "OSFSettings.SetBool" "osf.suit-protocol" "companion.enabled" {comp_val}',
    ]


SCRIPTS: dict[str, tuple[str, list[str]]] = {
    "sp_prep": (
        "Session baseline: camera, FOV, Constellation gear, Belt clip, Companions ON",
        [
            *cam_baseline(),
            *vanilla_av_baseline(),
            *osf_settings("automatic", "clipped", True),
            *equip_player_set(
                FORM["constellation_suit"],
                FORM["constellation_pack"],
                FORM["constellation_helmet"],
            ),
            'cgf "Game.ForceThirdPerson"',
        ],
    ),
    "sp_01": (
        "Beat 1 (3P Seal) & Beat 8b (Final Seal): Cydonia interior, Manual, Belt clip",
        [
            *cam_baseline(),
            *vanilla_av_baseline(),
            *osf_settings("manual", "clipped", True),
            *equip_player_set(
                FORM["constellation_suit"],
                FORM["constellation_pack"],
                FORM["constellation_helmet"],
            ),
            'cgf "Game.ForceThirdPerson"',
            "coc CityCydoniaMainLevel",
        ],
    ),
    "sp_02": (
        "Beat 2 (Mars Vacuum): Mars exterior outside Cydonia, Automatic, daylight",
        [
            *cam_baseline(),
            *vanilla_av_baseline(),
            *osf_settings("automatic", "clipped", True),
            'cgf "Game.ForceThirdPerson"',
            "set GameHour to 10",
            f"player.moveto {FORM['door_cydonia_entry']}",
        ],
    ),
    "sp_03a": (
        "Beat 3a (1P Removal): Mars exterior facing Cydonia entry, Automatic, First Person, Mark I set",
        [
            *cam_baseline(),
            *vanilla_av_baseline(),
            *osf_settings("automatic", "clipped", True),
            *equip_player_set(
                FORM["mark1_suit"],
                FORM["mark1_pack"],
                FORM["mark1_helmet"],
            ),
            'cgf "Game.ForceFirstPerson"',
            f"player.moveto {FORM['door_cydonia_entry']}",
        ],
    ),
    "sp_03b": (
        "Beat 3b (1P Equip): Cydonia interior facing exit, Manual, First Person, Mark I set",
        [
            *cam_baseline(),
            *vanilla_av_baseline(),
            *osf_settings("manual", "clipped", True),
            *equip_player_set(
                FORM["mark1_suit"],
                FORM["mark1_pack"],
                FORM["mark1_helmet"],
            ),
            'cgf "Game.ForceFirstPerson"',
            "coc CityCydoniaMainLevel",
        ],
    ),
    "sp_04": (
        "Beat 4 (Home & Belt Carabiner Peak): Mars exterior at Cydonia entry, Automatic, 3P, UC Marine + Deep Recon",
        [
            *cam_baseline(),
            *vanilla_av_baseline(),
            *osf_settings("automatic", "clipped", True),
            *equip_player_set(
                FORM["ucmarine_suit"],
                FORM["ucmarine_pack"],
                FORM["deeprecon_helmet"],
            ),
            'cgf "Game.ForceThirdPerson"',
            f"player.moveto {FORM['door_cydonia_entry']}",
        ],
    ),
    "sp_05": (
        "Beat 5 (Crew / Followers): Mars exterior at Cydonia entry, Automatic, Cydonia Assault set (run sp_crew after load)",
        [
            *cam_baseline(),
            *vanilla_av_baseline(),
            *osf_settings("automatic", "clipped", True),
            *equip_player_set(
                FORM["cydonia_suit"],
                FORM["cydonia_pack"],
                FORM["cydonia_helmet"],
            ),
            'cgf "Game.ForceThirdPerson"',
            f"player.moveto {FORM['door_cydonia_entry']}",
        ],
    ),
    "sp_06": (
        "Beat 6 (Carry, Dialogue, Photo Mode): The Lodge interior, Manual, Belt clip (run sp_crew after load)",
        [
            *cam_baseline(),
            *vanilla_av_baseline(),
            *osf_settings("manual", "clipped", True),
            *equip_player_set(
                FORM["constellation_suit"],
                FORM["constellation_pack"],
                FORM["constellation_helmet"],
            ),
            'cgf "Game.ForceThirdPerson"',
            "set GameHour to 11",
            "coc CityNewAtlantisLodgeInt",
        ],
    ),
    "sp_06a": (
        "Beat 6a alt / Beat 7 backdrop: New Atlantis Lodge plaza, bright daylight, suit visible",
        [
            *cam_baseline(),
            *vanilla_av_baseline(),
            *osf_settings("manual", "clipped", True),
            *equip_player_set(
                FORM["constellation_suit"],
                FORM["constellation_pack"],
                FORM["constellation_helmet"],
            ),
            'cgf "Game.ForceThirdPerson"',
            "set GameHour to 11",
            "coc NATheLodge",
        ],
    ),
    "sp_07a": (
        "Beat 7a (Variety 1): Equip Power Assist Armor full set (red shell) + seal ready for toggle",
        [
            *cam_baseline(),
            *vanilla_av_baseline(),
            *osf_settings("manual", "clipped", True),
            *equip_player_set(
                FORM["paa_suit"],
                FORM["paa_pack"],
                FORM["paa_helmet"],
            ),
            'cgf "Game.ForceThirdPerson"',
            'cgf "SuitProtocolNative.RequestState" true 1 true',
        ],
    ),
    "sp_07b": (
        "Beat 7b (Variety 2): Equip Ryujin Stealth full set (narrow black shell) + seal ready for toggle",
        [
            *cam_baseline(),
            *vanilla_av_baseline(),
            *osf_settings("manual", "clipped", True),
            *equip_player_set(
                FORM["ryujin_suit"],
                FORM["ryujin_pack"],
                FORM["ryujin_helmet"],
            ),
            'cgf "Game.ForceThirdPerson"',
            'cgf "SuitProtocolNative.RequestState" true 1 true',
        ],
    ),
    "sp_07c": (
        "Beat 7c (Variety 3): Equip UC Tactical Agility full set + seal ready for toggle",
        [
            *cam_baseline(),
            *vanilla_av_baseline(),
            *osf_settings("manual", "clipped", True),
            *equip_player_set(
                FORM["tactical_suit"],
                FORM["tactical_pack"],
                FORM["tactical_helmet"],
            ),
            'cgf "Game.ForceThirdPerson"',
            'cgf "SuitProtocolNative.RequestState" true 1 true',
        ],
    ),
    "sp_08a": (
        "Beat 8a (Clean Settings Menu): The Lodge warm backdrop, Automatic, Belt clip",
        [
            *cam_baseline(),
            *vanilla_av_baseline(),
            *osf_settings("automatic", "clipped", True),
            'cgf "Game.ForceThirdPerson"',
            "coc CityNewAtlantisLodgeInt",
        ],
    ),
    "sp_airlock": (
        "Bonus Beat 1/2 (Real Airlock): Luna Relay exterior (run sp_airlock_in after load)",
        [
            *cam_baseline(),
            *vanilla_av_baseline(),
            *osf_settings("automatic", "clipped", True),
            *equip_player_set(
                FORM["constellation_suit"],
                FORM["constellation_pack"],
                FORM["constellation_helmet"],
            ),
            'cgf "Game.ForceThirdPerson"',
            "coc LC126MoonbaseExt04",
        ],
    ),
    "sp_airlock_in": (
        "Step into Luna Relay airlock chamber (run after sp_airlock finishes loading)",
        [
            f"{FORM['luna_outer_door']}.unlock",
            f"{FORM['luna_inner_door']}.unlock",
            f"player.moveto {FORM['luna_chamber']}",
            "player.setangle z 135",
        ],
    ),
    "sp_10b": (
        "Beat 10b (Coda Mod Side): Cydonia interior exit door, Automatic, exact FOV (save TRAILER-10-coda here!)",
        [
            *cam_baseline(),
            *vanilla_av_baseline(),
            *osf_settings("automatic", "clipped", True),
            *equip_player_set(
                FORM["constellation_suit"],
                FORM["constellation_pack"],
                FORM["constellation_helmet"],
            ),
            'cgf "Game.ForceThirdPerson"',
            "coc CityCydoniaMainLevel",
        ],
    ),
    "sp_10a": (
        "Beat 10a (Coda Vanilla Side, mod disabled): Exact matching FOV & AVs with zero OSF calls",
        [
            *cam_baseline(),
            *vanilla_av_baseline(),
            'cgf "Game.ForceThirdPerson"',
        ],
    ),
    "sp_crew": (
        "Helper (after cell load): Move Sarah beside you in her Constellation suit & helmet",
        [
            f"{FORM['sarah']}.moveto player -1.2 1.8 0",
            f"{FORM['sarah']}.additem {FORM['sarah_suit']} 1",
            f"{FORM['sarah']}.equipitem {FORM['sarah_suit']}",
            f"{FORM['sarah']}.additem {FORM['sarah_pack']} 1",
            f"{FORM['sarah']}.equipitem {FORM['sarah_pack']}",
            f"{FORM['sarah']}.additem {FORM['sarah_helmet']} 1",
            f"{FORM['sarah']}.equipitem {FORM['sarah_helmet']}",
        ],
    ),
    "sp_crew2": (
        "Helper (after cell load): Move Sarah + Andreja beside you in Constellation gear",
        [
            f"{FORM['sarah']}.moveto player -1.2 1.8 0",
            f"{FORM['sarah']}.additem {FORM['sarah_suit']} 1",
            f"{FORM['sarah']}.equipitem {FORM['sarah_suit']}",
            f"{FORM['sarah']}.additem {FORM['sarah_pack']} 1",
            f"{FORM['sarah']}.equipitem {FORM['sarah_pack']}",
            f"{FORM['sarah']}.additem {FORM['sarah_helmet']} 1",
            f"{FORM['sarah']}.equipitem {FORM['sarah_helmet']}",
            f"{FORM['andreja']}.moveto player 1.2 1.8 0",
            f"{FORM['andreja']}.additem {FORM['andreja_suit']} 1",
            f"{FORM['andreja']}.equipitem {FORM['andreja_suit']}",
            f"{FORM['andreja']}.additem {FORM['sarah_pack']} 1",
            f"{FORM['andreja']}.equipitem {FORM['sarah_pack']}",
            f"{FORM['andreja']}.additem {FORM['sarah_helmet']} 1",
            f"{FORM['andreja']}.equipitem {FORM['sarah_helmet']}",
        ],
    ),
    "sp_wear_con": (
        "Wardrobe (run after any location script): Constellation set",
        equip_player_set(FORM["constellation_suit"], FORM["constellation_pack"], FORM["constellation_helmet"]),
    ),
    "sp_wear_mark1": (
        "Wardrobe: Mark I set",
        equip_player_set(FORM["mark1_suit"], FORM["mark1_pack"], FORM["mark1_helmet"]),
    ),
    "sp_wear_cyd": (
        "Wardrobe: Cydonia Assault set",
        equip_player_set(FORM["cydonia_suit"], FORM["cydonia_pack"], FORM["cydonia_helmet"]),
    ),
    "sp_wear_recon": (
        "Wardrobe: UC Marine suit + Deep Recon bubble-visor helmet",
        equip_player_set(FORM["ucmarine_suit"], FORM["ucmarine_pack"], FORM["deeprecon_helmet"]),
    ),
    "sp_wear_paa": (
        "Wardrobe: Power Assist Armor set",
        equip_player_set(FORM["paa_suit"], FORM["paa_pack"], FORM["paa_helmet"]),
    ),
    "sp_wear_ryujin": (
        "Wardrobe: Ryujin Stealth set",
        equip_player_set(FORM["ryujin_suit"], FORM["ryujin_pack"], FORM["ryujin_helmet"]),
    ),
    "sp_wear_tac": (
        "Wardrobe: UC Tactical Agility set",
        equip_player_set(FORM["tactical_suit"], FORM["tactical_pack"], FORM["tactical_helmet"]),
    ),
    "sp_stow": (
        "Helper: Instantly stow player helmet onto belt carabiner (ready to shoot Seal or Carry)",
        [
            'cgf "SuitProtocolNative.RequestState" false 1 true',
        ],
    ),
    "sp_seal": (
        "Helper: Instantly seal player helmet onto head (ready to shoot Removal)",
        [
            'cgf "SuitProtocolNative.RequestState" true 1 true',
        ],
    ),
    "sp_cam": (
        "Helper: Re-apply locked FOV 70, disable idle vanity orbit, and smooth free-cam speed",
        [
            *cam_baseline(),
        ],
    ),
    "sp_reset": (
        "Post-shoot cleanup: restore Automatic mode, Belt clip, vanity orbit, default free-cam speed",
        [
            'cgf "Utility.SetINIBool" "bDisableAutoVanityMode:Camera" false',
            "sucsm 10",
            *osf_settings("automatic", "clipped", True),
        ],
    ),
}


def print_cheatsheet() -> None:
    print("Suit Protocol Trailer Console Batch Commands (open ~ console, type `bat <name>`):\n")
    for name, (desc, _) in SCRIPTS.items():
        print(f"  bat {name:<14}  {desc}")
    print("\nTip: Frame your starting angle after teleporting, then run `save TRAILER-01` (etc.)")
    print("     so retakes reload in one command (`load TRAILER-01`). Use `tm` to hide/show HUD.")


def install_scripts(game_root: Path) -> None:
    LOCAL_BAT_DIR.mkdir(parents=True, exist_ok=True)
    game_root_ok = game_root.is_dir()
    installed = 0
    for name, (_, lines) in SCRIPTS.items():
        content = "\n".join(lines) + "\n"
        (LOCAL_BAT_DIR / f"{name}.txt").write_text(content, encoding="ascii")
        if game_root_ok:
            (game_root / f"{name}.txt").write_text(content, encoding="ascii")
            installed += 1

    print(f"Generated {len(SCRIPTS)} batch scripts in {LOCAL_BAT_DIR}")
    if game_root_ok:
        print(f"Installed {installed} live batch scripts in {game_root}")
    else:
        print(f"Warning: Starfield root not found at {game_root}; skipped game-root install.")


def remove_scripts(game_root: Path) -> None:
    removed = 0
    for name in SCRIPTS:
        target = game_root / f"{name}.txt"
        if target.is_file():
            target.unlink()
            removed += 1
    print(f"Removed {removed} sp_*.txt scripts from {game_root}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Manage Starfield bat setup scripts for trailer capture")
    parser.add_argument("--game-root", type=Path, default=None, help="Starfield game root folder (auto-detected if omitted)")
    parser.add_argument("--list", action="store_true", help="Print the in-game cheat sheet only")
    parser.add_argument("--remove", action="store_true", help="Remove installed sp_*.txt files from Starfield root")
    args = parser.parse_args()
    game_root = args.game_root or detect_game_root()

    if args.list:
        print_cheatsheet()
        return 0
    if args.remove:
        remove_scripts(game_root)
        return 0

    install_scripts(game_root)
    print()
    print_cheatsheet()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
