"""Generate an isolated, non-distributable Corsair ARMO override with no world model."""
import argparse
from pathlib import Path
import struct

from build_helmet_fixture import record, source_records, sub


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("master", type=Path, help="Installed Starfield.esm")
    parser.add_argument("output", type=Path, help="Private directory with the extracted skin pack")
    args = parser.parse_args()
    armor = 0x66829
    fields, version = source_records(args.master, {(b"ARMO", armor)})[b"ARMO"]
    if not dict(fields).get(b"MOD2") or dict(fields).get(b"MODL") != struct.pack("<I", 0x6682F):
        raise ValueError("Unexpected Corsair model records")
    # Use a non-localized name and description in this private master.
    strings = {b"FULL": "Corsair without world model", b"DESC": "Private Suit Protocol fixture"}
    payload = b"".join(sub(key, strings.get(key, data)) for key, data in fields if key not in (b"MOD2", b"MOD3", b"FLLD"))
    body = record(b"ARMO", armor, payload, version)
    group = struct.pack("<4sI4sIHHHH", b"GRUP", 24 + len(body), b"ARMO", 0, 0, 0, 0, 0)
    header = sub(b"HEDR", struct.pack("<fII", 0.96, 1, 0x800))
    header += sub(b"CNAM", "Suit Protocol private test") + sub(b"MAST", "Starfield.esm") + sub(b"INCC", bytes(4))
    plugin = args.output / "SuitProtocolCorsairNoWorld.esm"
    with plugin.open("xb") as stream:
        stream.write(record(b"TES4", 0, header, version, 1) + group + body)
    check = dict(source_records(plugin, {(b"ARMO", armor)})[b"ARMO"][0])
    if b"MOD2" in check or b"MOD3" in check or check[b"MODL"] != dict(fields)[b"MODL"]:
        raise ValueError("Unexpected world or worn model in the generated override")
    print(plugin)


if __name__ == "__main__":
    main()
