"""Build a local MO2 override from an extracted Mark M 1.3 installation."""
import argparse
from pathlib import Path
import struct
import zipfile


HELMET = "meshes/clothes/MarkM/MarkM_Helmet.nif"


def external(indices, vertices, path):
    return struct.pack("<B4I", 1, indices, vertices, 0x40, len(path)) + path


def fix_helmet(source):
    # Only accept the 21-block Mark M 1.3 worn NIF. Keep each BSGeometry
    # through LOD0, then encode three absent slots and update its block size.
    header = b"Gamebryo File Format, Version 20.2.0.7\n" + struct.pack("<IBIII", 0x14020007, 1, 12, 21, 172)
    if len(source) != 2828 or not source.startswith(header):
        raise ValueError("Expected the original Mark M 1.3 worn helmet")
    size_table = 300
    blocks = 1472
    sizes = struct.unpack_from("<21I", source, size_table)
    if blocks + sum(sizes) != len(source) - 8:
        raise ValueError("Unexpected Mark M block sizes")

    visor = external(8886, 1571, rb"MarkM\MarkM_Visor")
    shell = external(34311, 7440, rb"MarkM\MarkM_Helmet")
    missing = {
        7: (visor, external(624, 194, rb"95ae810f8827fc0b217c\f95b43eca95222090ad8") + b"\0\0"),
        14: (shell, external(6438, 2277, rb"e60b631fb6ee8d5d55d7\0b2a78bfa41368405238") +
             external(4887, 2008, rb"a837f4fbb6c5e34dfa70\b7c36e9b81ab856a7fff") + b"\0"),
    }
    result = bytearray(source)
    # Work backwards so edits never move a block still to be checked.
    for index in sorted(missing, reverse=True):
        lod0, tail = missing[index]
        start = blocks + sum(sizes[:index])
        end = start + sizes[index]
        if source[start + 136:end] != lod0 + tail:
            raise ValueError(f"Unexpected mesh references in Mark M block {index}")
        result[end - len(tail):end] = bytes(3)
        struct.pack_into("<I", result, size_table + index * 4, sizes[index] - len(tail) + 3)
    return bytes(result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mod", type=Path, help="Mark M folder containing meshes/")
    parser.add_argument("output", type=Path, help="New ZIP to install after Mark M")
    args = parser.parse_args()
    fixed = fix_helmet((args.mod / HELMET).read_bytes())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(args.output, "x", zipfile.ZIP_DEFLATED) as archive:
        archive.writestr(HELMET, fixed)


if __name__ == "__main__":
    main()
