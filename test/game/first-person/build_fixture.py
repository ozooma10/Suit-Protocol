"""Stage a private stock-graph probe using locally supplied Player Helmet Animation 1.0 assets."""
import argparse
from pathlib import Path
import struct
import sys
import tempfile
from xml.etree import ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from build_helmet_fixture import record, source_records, sub
from prepare_helmet_survey_assets import Archives


def group(tag, records):
    data = b"".join(records)
    return struct.pack("<4sI4sIHHHH", b"GRUP", 24 + len(data), tag, 0, 0, 0, 0, 0) + data


def write_asset(root, name, data):
    target = root / name
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(data)


def build(archive, master, output):
    # Only the first-person clips and matched hand prop are borrowed. The records
    # below use independent IDs; the original quest, DLL and graph are absent.
    base = "actors/human/_1stperson/animations"
    assets = Archives()
    records = []
    scratch = tempfile.TemporaryDirectory()
    try:
        assets.add(archive)

        def read(name):
            path, _ = assets.extract(name, Path(scratch.name))
            return path.read_bytes()

        idles = ((0x800, "Remove", "off"), (0x801, "Stop", "stop"), (0x804, "Equip", "on"))
        for local_id, label, original in idles:
            source = f"meshes/{base}/aec_helm/aec_helm_{original}_1p"
            own = f"{base}/suitprotocol/sp_constellation_{original}_1p"
            motion = read(source + ".af")
            sidecar = read(source + ".afx")
            xml = ET.fromstring(sidecar)
            editor_id = f"SPConstellation{label}1P"
            xml.find("tag").text = editor_id
            xml.find("filename").text = own.split("/")[-1] + ".af"
            write_asset(output, "meshes/" + own + ".af", motion)
            write_asset(output, "meshes/" + own + ".afx", ET.tostring(xml, encoding="utf-8"))
            fields = sub(b"EDID", editor_id) + sub(b"DNAM", r"AnimTextData\Tables\Graphs\Human_1stPersonRoot.agx")
            fields += sub(b"ENAM", "DynamicIdle") + sub(b"ANAM", bytes(8)) + sub(b"FNAM", bytes([1]))
            fields += sub(b"GNAM", own.replace("/", "\\") + ".af")
            records.append(record(b"IDLE", 0x01000000 | local_id, fields, 581))
        prop = read("meshes/animobjects/aechelm/spacesuit_constellation_helmet_go.nif")
        model = r"AnimObjects\SuitProtocol\ConstellationHand.nif"
        write_asset(output, "meshes/" + model.replace("\\", "/"), prop)
        anio = sub(b"EDID", "SPConstellationHandProp") + sub(b"MODL", model) + sub(b"FLLD", struct.pack("<I", 1))
        # Give the short visor cover its own identity so removing it can never
        # remove a vanilla quest's or another mod's active HoldAtBlackImod.
        fields, version = source_records(master, {(b"IMAD", 0x449D0)})[b"IMAD"]
        cover = b"".join(sub(key, "SPConstellationVisorCover" if key == b"EDID" else value) for key, value in fields)
        header = sub(b"HEDR", struct.pack("<fII", 0.96, 5, 0x805)) + sub(b"CNAM", "Suit Protocol private prototype")
        header += sub(b"MAST", "Starfield.esm") + sub(b"DATA", bytes(8)) + sub(b"INCC", bytes(4))
        plugin = record(b"TES4", 0, header, 581, 1) + group(b"IDLE", records)
        plugin += group(b"ANIO", [record(b"ANIO", 0x01000802, anio, 581)])
        plugin += group(b"IMAD", [record(b"IMAD", 0x01000803, cover, version)])
        write_asset(output, "SuitProtocolFirstPerson.esm", plugin)
    finally:
        assets.close()
        scratch.cleanup()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("master", type=Path, help="installed Starfield.esm")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    build(args.archive, args.master, args.output)
