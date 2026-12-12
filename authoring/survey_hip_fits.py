"""Audit base-game stowed helmets against the unmodified suit meshes.

Run from the repo root after building suit-protocol-hip-survey. Only the
selected Starfield.esm records and Bethesda mesh archives are read. The
native survey uses the plugin's fit catalog, skinning and placement code.
"""
import argparse
import csv
import json
from pathlib import Path
import re
import struct
import subprocess
import tempfile

from installed_helmet_assets import (DataFiles, InstalledAssets, armor_records,
                                     installed_helmets, load_plugins, model_path, string_field)


def catalog(data):
    ordered, plugins = load_plugins(DataFiles([data]), ["starfield.esm"])
    records = {form: (tag, fields) for form, tag, fields, deleted in armor_records(ordered[0]) if not deleted}
    suits, models = {}, set()
    for form, (tag, fields) in records.items():
        if tag != b"ARMO":
            continue
        slots = int.from_bytes(fields.get(b"BO64", [b""])[0], "little")
        if not slots & (1 << 35) or slots & (1 << 36):
            continue
        if (0x23C7C0,) not in struct.iter_unpack("<I", fields.get(b"KWDA", [b""])[0]):
            continue
        name = string_field(fields, b"EDID")
        if "child" in name.lower():
            continue
        refs = [records[int.from_bytes(x, "little")][1] for x in fields.get(b"MODL", [])]
        variants = {}
        for sex, slot in (("male", b"MOD2"), ("female", b"MOD3")):
            paths = {model_path(string_field(r, slot) or string_field(r, b"MOD2")) for r in refs}
            paths.discard("")
            variants[sex] = sorted(paths)
            models.update(paths)
        suits[f"starfield.esm|{form:06X}"] = dict(name=name, **variants)
    helmets = {}
    for item in installed_helmets(ordered, plugins)[0]:
        if "child" in item["editorId"].lower():
            continue
        if item["wornFemale"] and item["wornFemale"] != item["wornMale"]:
            raise ValueError("Separate female helmet geometry requires a new survey")
        ground, worn = item["ground"], item["wornMale"]
        helmets[item["form"]] = dict(name=item["editorId"], ground=ground, worn=worn)
        models.update((ground, worn))
    return dict(suits=suits, helmets=helmets), models


def stage(data, folder, models):
    source = InstalledAssets(DataFiles([]))
    try:
        for name in ("Meshes01", "Meshes02", "MeshesPatch"):
            source.add_archive(data / f"Starfield - {name}.ba2")
        meshes = set()
        for model in sorted(models):
            path = "meshes/" + model
            raw = source.read(path)[0]
            (folder / path).parent.mkdir(parents=True, exist_ok=True)
            (folder / path).write_bytes(raw)
            for ref in re.findall(rb"[a-f0-9]{20}[\\/][a-f0-9]{20}", raw, re.I):
                meshes.add("geometries/" + ref.decode().lower().replace("\\", "/") + ".mesh")
        for path in sorted(meshes):
            (folder / path).parent.mkdir(parents=True, exist_ok=True)
            (folder / path).write_bytes(source.read(path)[0])
    finally:
        source.close()


def check_results(output, spec, fits):
    published = json.loads(fits.read_text(encoding="utf-8"))["suits"]
    expected = {(suit, sex, helmet) for suit in spec["suits"] for sex in ("male", "female")
                for helmet in spec["helmets"]}
    used, issues = set(), []
    count = len(expected)
    changed = 0
    with (output / "survey.csv").open(newline="", encoding="utf-8") as report:
        for row in csv.DictReader(report):
            key = suit, _, helmet = row["suit"], row["sex"], row["helmet"]
            expected.remove(key)
            entries = published.get(suit, {})
            entry = helmet if helmet in entries else ""
            if entry not in entries:
                continue
            changed += 1
            used.add((suit, entry))
            if entries[entry] != [int(row[k]) for k in ("along", "height", "clearance")]:
                issues.append((key, "wrong fit"))
            for surface in ("belt", "tucked", "strap", "front"):
                if int(row["fit_" + surface]) > int(row["auto_" + surface]):
                    issues.append((key, surface))
            # Require contact on at least 90% of the plate's 19 x 25 mm back.
            if int(row["fit_back"]) < 0.9 * 475:
                issues.append((key, "detached clamp"))
    unused = {(suit, h) for suit, entries in published.items() for h in entries} - used
    print(f"Checked {count - len(expected)} suit/sex/helmet combinations, {changed} adjusted")
    if expected or unused or issues:
        raise ValueError(f"{len(expected)} missing, {unused=}, {len(issues)} regressions: {issues[:5]}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("data", type=Path)
    parser.add_argument("--exe", type=Path, default=Path("build/windows/x64/releasedbg/suit-protocol-hip-survey.exe"))
    parser.add_argument("--output", type=Path, default=Path("build/hip-survey"))
    parser.add_argument("--fits", type=Path, default=Path("dist/SFSE/Plugins/SuitProtocol/HipFits.json"))
    args = parser.parse_args()
    if not args.fits.is_file():
        parser.error(f"Missing {args.fits}")
    spec, models = catalog(args.data)
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "catalog.json").write_text(json.dumps(spec, indent=2), encoding="utf-8")
    with tempfile.TemporaryDirectory(prefix="hip-survey-") as directory:
        stage(args.data, Path(directory), models)
        subprocess.run([args.exe.resolve(), directory, args.output.resolve(), args.fits.resolve()], check=True)
    check_results(args.output, spec, args.fits)


if __name__ == "__main__":
    main()
