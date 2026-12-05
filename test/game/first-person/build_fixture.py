"""Build the Constellation first-person idles and plugin from the installed Starfield rigs."""
import argparse
from pathlib import Path
import struct
import sys
import tempfile
from xml.etree import ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from build_helmet_fixture import record, source_records, sub
from prepare_helmet_survey_assets import Archives
from retarget_arms import build_motions


def group(tag, records):
    data = b"".join(records)
    return struct.pack("<4sI4sIHHHH", b"GRUP", 24 + len(data), tag, 0, 0, 0, 0, 0) + data


def write_asset(root, name, data):
    target = root / name
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(data)


def idle_metadata(editor_id, filename, frames, stop):
    root = ET.Element("root")
    for key, value in (("is_state", "1"), ("tag", editor_id), ("filename", filename),
                       ("rampout", "6"), ("compression", "3")):
        ET.SubElement(root, key).text = value
    flags = ET.SubElement(root, "flags")
    # Animation Driven would take the player's heading from the clip's empty
    # root track and lock the first-person view's yaw for the whole motion.
    ET.SubElement(flags, "flag").text = "Motion Driven"
    variables = ET.SubElement(root, "variables")
    names = ["bNoRightHandIK", "bNoLeftHandIK"]
    if not stop:
        names.append("AnimObjActive")
    for name in names:
        variable = ET.SubElement(variables, "variable")
        for key, value in (("name", name), ("start", "0"), ("end", str(frames - 1))):
            ET.SubElement(variable, key).text = value
    ET.SubElement(root, "events")
    return ET.tostring(root, encoding="utf-8")


def build(master, output):
    base = "actors/human/_1stperson/animations/suitprotocol"
    assets = Archives()
    records = []
    scratch = tempfile.TemporaryDirectory()
    try:
        work = Path(scratch.name)
        assets.add(master.parent / "Starfield - Animations.ba2")
        rig_name = "characterassets/skeleton.rig"
        source_rig, _ = assets.extract("meshes/actors/human/" + rig_name, work)
        target_rig, _ = assets.extract("meshes/actors/human/_1stperson/" + rig_name, work)
        durations = build_motions(source_rig, target_rig, output / "meshes" / base, work)
        idles = ((0x800, "Remove", "off"), (0x801, "Stop", "stop"), (0x804, "Equip", "on"))
        for local_id, label, motion in idles:
            own = f"{base}/sp_constellation_{motion}_1p"
            editor_id = f"SPConstellation{label}1P"
            sidecar = idle_metadata(editor_id, own.split("/")[-1] + ".af", durations[motion], motion == "stop")
            write_asset(output, "meshes/" + own + ".afx", sidecar)
            fields = sub(b"EDID", editor_id) + sub(b"DNAM", r"AnimTextData\Tables\Graphs\Human_1stPersonRoot.agx")
            fields += sub(b"ENAM", "DynamicIdle") + sub(b"ANAM", bytes(8)) + sub(b"FNAM", bytes([1]))
            fields += sub(b"GNAM", own.replace("/", "\\") + ".af")
            records.append(record(b"IDLE", 0x01000000 | local_id, fields, 581))
        model = r"AnimObjects\AnimObjectSpacesuit_Constellation_Helmet.nif"
        anio = sub(b"EDID", "SPConstellationHandProp") + sub(b"MODL", model) + sub(b"FLLD", struct.pack("<I", 1))
        # Give the short visor cover its own identity so removing it can never
        # remove a vanilla quest's or another mod's active HoldAtBlackImod.
        fields, version = source_records(master, {(b"IMAD", 0x449D0)})[b"IMAD"]
        cover = b"".join(sub(key, "SPConstellationVisorCover" if key == b"EDID" else value) for key, value in fields)
        header = sub(b"HEDR", struct.pack("<fII", 0.96, 5, 0x805)) + sub(b"CNAM", "Suit Protocol")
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
    parser.add_argument("master", type=Path, help="installed Starfield.esm")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    build(args.master, args.output)
