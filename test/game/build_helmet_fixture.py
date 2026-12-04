"""Build a private installed-helmet fixture from the user's own Starfield assets.

No extracted assets belong in Git or a release. The new ARMO/ARMA and model paths
exercise discovery; rotating/translating every ground geometry ensures the old
built-in Deimos correction cannot pass by accident. Never edits installed assets.
"""
import argparse
import json
import mmap
from pathlib import Path
import struct
import sys
import tempfile
import zlib

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "authoring"))
from asset_io import digest, load_converter
from installed_helmet_assets import DataFiles, InstalledAssets
from prepare_helmet_survey_assets import subrecords


def sub(tag, value):
    if isinstance(value, str):
        value = value.encode() + b"\0"
    if len(value) > 65535:
        return b"XXXX\x04\0" + struct.pack("<I", len(value)) + tag + b"\0\0" + value
    return tag + struct.pack("<H", len(value)) + value


def record(tag, form, payload, version, flags=0):
    return struct.pack("<4sIIIIHH", tag, len(payload), flags, form, 0, version, 0) + payload


def source_records(path, wanted):
    result = {}
    groups = {tag for tag, _ in wanted}
    with path.open("rb") as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
        pos = 0
        while pos < len(data):
            tag = data[pos:pos + 4]
            size, flags, form = struct.unpack_from("<III", data, pos + 4)
            if tag == b"GRUP":
                top = struct.unpack_from("<I", data, pos + 12)[0] == 0
                pos += size if top and data[pos + 8:pos + 12] not in groups else 24
                continue
            if (tag, form) in wanted:
                payload = data[pos + 24:pos + 24 + size]
                if flags & 0x40000:
                    payload = zlib.decompress(payload[4:])
                result[tag] = (list(subrecords(payload)), struct.unpack_from("<H", data, pos + 20)[0])
            pos += 24 + size
    if len(result) != len(wanted):
        raise ValueError(f"Missing fixture source records in {path.name}: {wanted}")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--installed-report", type=Path, required=True)
    parser.add_argument("--mesh-converter", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.output.exists():
        raise ValueError("Refusing to overwrite an existing fixture output")
    report = json.loads(args.installed_report.read_text())
    files = DataFiles([Path(p) for p in report["dataRoots"]])
    source = InstalledAssets(files)
    converter = load_converter(args.mesh_converter)
    ground = "clothes/spacesuit_miner/ssminer_helmet_go.nif"
    worn = "clothes/spacesuit_miner/ssminer_helmet_m.nif"
    paths = {ground: "suitprotocol/test/offset_helmet_go.nif", worn: "suitprotocol/test/offset_helmet_m.nif"}
    angle = np.radians(23)
    delta = np.eye(4)
    delta[:3, :3] = [[np.cos(angle), -np.sin(angle), 0], [np.sin(angle), np.cos(angle), 0], [0, 0, 1]]
    delta[:3, 3] = [.037, -.021, .046]
    receipts = []
    try:
        for archive in report["archives"]:
            source.add_archive(Path(archive))
        with tempfile.TemporaryDirectory(prefix="suit-helmet-fixture-") as temporary:
            for original, custom in paths.items():
                blob, provenance = source.read("meshes/" + original)
                receipts.append(provenance)
                target = args.output / "meshes" / custom
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(blob)
                if original != ground:
                    continue
                base = Path(temporary) / "base.nif"
                base.write_bytes(blob)
                tree = json.loads(converter.ImportNifAsJson(str(base), False, ""))

                def move(node):
                    if "geometry_index" in node and node["geometry_index"] != 0xFFFFFFFF:
                        node["matrix"] = (delta @ np.array(node["matrix"])).tolist()
                    for child in node.get("children", []):
                        move(child)

                move(tree)
                status = converter.EditNifBSGeometries(str(base), json.dumps(tree), str(target.resolve()), temporary, False)
                if not status:
                    raise ValueError(f"Ground model edit failed: {status}")
                observed = json.loads(converter.ImportNifAsJson(str(target.resolve()), False, ""))
                for expected, actual in zip(tree["children"], observed["children"], strict=True):
                    if not np.allclose(expected["matrix"], actual["matrix"], atol=1e-6):
                        raise ValueError("Ground geometry edit did not round-trip")
    finally:
        source.close()

    records = source_records(files.find("Starfield.esm"), {(b"ARMO", 0x26BF0), (b"ARMA", 0x52790)})
    new_records = []
    for tag, form in ((b"ARMA", 0x01000800), (b"ARMO", 0x01000801)):
        fields, version = records[tag]
        payload = b""
        for key, value in fields:
            if key == b"EDID":
                value = "SuitProtocolOffsetHelmet" + ("AA" if tag == b"ARMA" else "")
            elif key == b"FULL":
                value = "Suit Protocol Offset Test Helmet"
            elif key == b"MOD2":
                value = paths[ground if tag == b"ARMO" else worn].replace("/", "\\")
            elif tag == b"ARMO" and key == b"MODL" and value == struct.pack("<I", 0x52790):
                value = struct.pack("<I", 0x01000800)
            payload += sub(key, value)
        body = record(tag, form, payload, version)
        new_records.append(struct.pack("<4sI4sIHHHH", b"GRUP", 24 + len(body), tag, 0, 0, 0, 0, 0) + body)
    # Starfield uses the 0.96 plugin header and INCC; do not emit Skyrim's
    # per-master DATA or a speculative 1.0 version that changes loader behavior.
    header = sub(b"HEDR", struct.pack("<fII", 0.96, 2, 0x802))
    header += sub(b"CNAM", "Suit Protocol private runtime fixture")
    header += sub(b"MAST", "Starfield.esm") + sub(b"INCC", struct.pack("<I", 0))
    plugin = args.output / "SuitProtocolHelmetFixture.esm"
    plugin.write_bytes(record(b"TES4", 0, header, version, 1) + b"".join(new_records))
    evidence = {"kind": "private generated test mod; not a published third-party helmet", "plugin": plugin.name,
                "armorLocalId": "000801", "editorId": "SuitProtocolOffsetHelmet", "models": paths,
                "groundDelta": delta.tolist(), "sourceAssets": receipts,
                "files": [{"path": str(p.relative_to(args.output)), "sha256": digest(p)}
                          for p in args.output.rglob("*") if p.is_file()]}
    (args.output / "fixture.json").write_text(json.dumps(evidence, indent=2) + "\n")
    print(json.dumps(evidence, indent=2))


if __name__ == "__main__":
    main()
