"""Stage the loose names Starfield indexes before loading SFSE plugins."""
import argparse
from pathlib import Path
import struct


def empty_hand_model():
    # A standalone, geometry-free NiNode. The runtime fills it with the equipped
    # model before the private animation object can refer to this resource.
    header = b"Gamebryo File Format, Version 20.2.0.7\n"
    header += struct.pack("<IBIII", 0x14020007, 1, 12, 1, 173)
    header += b"\x01\0" + struct.pack("<I", 3) + b"\x01\0\x01\0"
    root = struct.pack("<IIiI", 0, 0, -1, 14)
    root += struct.pack("<13f", 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1)
    root += struct.pack("<iI", -1, 0)
    name = b"SuitProtocol_EmptyHand"
    blocks = struct.pack("<HI", 1, 6) + b"NiNode" + struct.pack("<HI", 0, len(root))
    strings = struct.pack("<III", 1, len(name), len(name)) + name
    return header + blocks + strings + struct.pack("<I", 0) + root + struct.pack("<II", 1, 0)


def stage(data):
    models = data / "meshes/AnimObjects/SuitProtocol"
    models.mkdir(parents=True, exist_ok=True)
    clips = data / "meshes/actors/human/_1stperson/animations/suitprotocol"
    neutral = (clips / "sp_constellation_stop_1p.af").read_bytes()
    hand = empty_hand_model()
    for direction in ("on", "off"):
        baseline = f"sp_constellation_{direction}_1p.af"
        metadata = (clips / (baseline + "x")).read_bytes()
        if metadata.count(baseline.encode()) != 1:
            raise ValueError(f"Invalid first-person sidecar for {baseline}")
        for index in range(256):
            name = f"sp_grip_{direction}_{index:03}.af"
            (clips / name).write_bytes(neutral)
            (clips / (name + "x")).write_bytes(metadata.replace(baseline.encode(), name.encode()))
            if direction == "on":
                (models / f"sp_hand_{index:03}.nif").write_bytes(hand)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("data", type=Path)
    stage(parser.parse_args().data)
