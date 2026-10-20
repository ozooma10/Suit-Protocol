"""Prepare a base-game helmet survey from the user's Starfield installation.

Reads Starfield.esm ARMO/ARMA records and Starfield - Meshes*.ba2, with the
patch archive taking precedence. This is a base-game snapshot, not an xEdit
winning-override export: DLC, mods, templates and object-mod swaps are excluded.
Only standalone slot-36 helmets are surveyed; integrated suits are listed as skipped.
Extracted geometry stays in ignored authoring/local-assets; the manifest and
source hashes stay in ignored authoring/local. No installed files are modified.

The record reader follows the workspace's OSF Defeat/pack/tools/scan_esm.py;
the GNRL layout follows OSF Body/tools/ba2_tool.py. Only explicit helmet-slot
ARMO -> ARMA links are accepted. Ambiguous or absent models are reported.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import mmap
from pathlib import Path
import struct
import zlib

from survey_helmet_fits import load_converter, normalize


ROOT = Path(__file__).resolve().parents[1]
HELMET_SLOT = 1 << 36


def subrecords(data):
    offset, extended = 0, None
    while offset < len(data):
        if offset + 6 > len(data):
            raise ValueError("truncated subrecord header")
        tag, size = struct.unpack_from("<4sH", data, offset)
        offset += 6
        if tag == b"XXXX":
            if size != 4 or offset + 4 > len(data):
                raise ValueError("invalid extended subrecord size")
            extended = struct.unpack_from("<I", data, offset)[0]
            offset += 4
            continue
        size = extended if extended is not None else size
        extended = None
        if offset + size > len(data):
            raise ValueError(f"truncated {tag!r} subrecord")
        yield tag, data[offset:offset + size]
        offset += size
    if extended is not None:
        raise ValueError("dangling extended subrecord size")


def armor_records(path):
    records = {}
    with path.open("rb") as handle, mmap.mmap(handle.fileno(), 0, access=mmap.ACCESS_READ) as data:
        if data[:4] != b"TES4":
            raise ValueError(f"not a TES4 plugin: {path}")
        offset = 0
        while offset < len(data):
            if offset + 24 > len(data):
                raise ValueError("truncated record header")
            tag = data[offset:offset + 4]
            size, flags, form_id = struct.unpack_from("<III", data, offset + 4)
            if tag == b"GRUP":
                if size < 24 or offset + size > len(data):
                    raise ValueError("invalid group size")
                group_type = struct.unpack_from("<i", data, offset + 12)[0]
                offset += size if group_type == 0 and data[offset + 8:offset + 12] not in (
                    b"ARMO", b"ARMA") else 24
                continue
            if offset + 24 + size > len(data):
                raise ValueError("truncated record data")
            if tag in (b"ARMO", b"ARMA") and not flags & 0x20:  # Deleted.
                payload = data[offset + 24:offset + 24 + size]
                if flags & 0x40000:
                    expected = struct.unpack_from("<I", payload)[0]
                    payload = zlib.decompress(payload[4:])
                    if len(payload) != expected:
                        raise ValueError("decompressed record size mismatch")
                fields = {}
                for key, value in subrecords(payload):
                    fields.setdefault(key, []).append(value)
                records[form_id] = (tag, fields)
            offset += 24 + size
    return records


def string_field(fields, key):
    return fields.get(key, [b""])[0].rstrip(b"\0").decode("utf-8")


def helmet_slot(fields):
    value = fields.get(b"BO64", [b"\0" * 8])[0]
    return bool(len(value) == 8 and struct.unpack("<Q", value)[0] & HELMET_SLOT)


def make_manifest(records):
    helmets, skipped = [], []
    for form_id, (tag, fields) in sorted(records.items()):
        if tag != b"ARMO" or not helmet_slot(fields):
            continue
        label = {"editorId": string_field(fields, b"EDID"), "formId": f"{form_id:08X}"}
        if struct.unpack("<Q", fields[b"BO64"][0])[0] != HELMET_SLOT:
            skipped.append({**label, "reason": "not a standalone helmet (occupies additional biped slots)"})
            continue
        ground = string_field(fields, b"MOD2")
        addons = []
        for value in fields.get(b"MODL", []):
            if len(value) != 4:
                continue
            addon_id = struct.unpack("<I", value)[0]
            addon_tag, addon = records.get(addon_id, (None, {}))
            if addon_tag == b"ARMA" and helmet_slot(addon) and string_field(addon, b"MOD2"):
                addons.append((addon_id, addon))
        if not ground or len(addons) != 1:
            skipped.append({**label, "reason": "missing ground model" if not ground else
                            f"expected one explicit helmet-slot addon, found {len(addons)}"})
            continue
        addon_id, addon = addons[0]
        helmets.append({
            **label, "ground": ground, "wornMale": string_field(addon, b"MOD2"),
            # Leave absent female models unspecified; do not invent a second fit.
            "wornFemale": string_field(addon, b"MOD3") or None,
            "armorAddonFormId": f"{addon_id:08X}",
            "armorAddonEditorId": string_field(addon, b"EDID"),
        })
    return helmets, skipped


class Archives:
    def __init__(self):
        self.handles, self.maps, self.entries = [], [], {}

    def add(self, path):
        handle = path.open("rb")
        self.handles.append(handle)
        data = mmap.mmap(handle.fileno(), 0, access=mmap.ACCESS_READ)
        self.maps.append(data)
        magic, version, kind, count, names_offset = struct.unpack_from("<4sI4sIQ", data)
        if magic != b"BTDX" or version not in (2, 3) or kind != b"GNRL":
            raise ValueError(f"unsupported archive: {path}")
        record_base = 32 if version == 2 else 36
        cursor = names_offset
        for index in range(count):
            length = struct.unpack_from("<H", data, cursor)[0]
            cursor += 2
            name = normalize(data[cursor:cursor + length].decode("ascii"))
            cursor += length
            self.entries[name] = (data, record_base + index * 36, path)

    def extract(self, name, root):
        name = normalize(name)
        if name not in self.entries:
            raise FileNotFoundError(f"archive asset missing: {name}")
        data, offset, archive = self.entries[name]
        _, _, _, _, start, packed, unpacked, _ = struct.unpack_from("<I4sIIQIII", data, offset)
        blob = data[start:start + (packed or unpacked)]
        if packed:
            blob = zlib.decompress(blob)
        if len(blob) != unpacked:
            raise ValueError(f"extracted size mismatch: {name}")
        relative = "nif/" + name.removeprefix("meshes/") if name.startswith("meshes/") else name
        destination = (root / relative).resolve()
        if not destination.is_relative_to(root.resolve()):
            raise ValueError(f"asset path escapes output: {name}")
        # Avoid silently replacing a separately extracted or edited local asset.
        if destination.exists() and destination.read_bytes() != blob:
            raise ValueError(f"local asset differs; choose a fresh --assets directory: {destination}")
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_bytes(blob)
        return destination, {"path": name, "archive": archive.name, "bytes": len(blob),
                             "sha256": hashlib.sha256(blob).hexdigest()}

    def close(self):
        for data in self.maps:
            data.close()
        for handle in self.handles:
            handle.close()


def prepare(args):
    plugin = args.data / "Starfield.esm"
    records = armor_records(plugin)
    helmets, skipped = make_manifest(records)
    if not helmets:
        raise ValueError("no explicit helmet model pairs found")
    archives = Archives()
    provenance, extracted = [], {}
    try:
        # Deterministic order: base chunks first, patch last.
        archive_paths = sorted(args.data.glob("Starfield - Meshes[0-9][0-9].ba2"))
        patch = args.data / "Starfield - MeshesPatch.ba2"
        if patch.exists():
            archive_paths.append(patch)
        if not archive_paths:
            raise FileNotFoundError("no Starfield mesh archives found")
        for archive in archive_paths:
            archives.add(archive)
        converter = load_converter(args.mesh_converter.resolve())

        def extract(path):
            path = normalize(path)
            if path not in extracted:
                destination, source = archives.extract(path, args.assets)
                extracted[path] = destination
                provenance.append(source)
            return extracted[path]

        paths = sorted({normalize(h[k]) for h in helmets
                        for k in ("ground", "wornMale", "wornFemale") if h[k]})
        for path in paths:
            nif = extract("meshes/" + path.removeprefix("meshes/"))
            model = json.loads(converter.ImportNifAsJson(str(nif), False, ""))
            for geometry in model.get("geometries", []):
                if geometry.get("use_internal_geom_data"):
                    continue
                for lod in geometry.get("geo_mesh_lod", [])[:1]:
                    factory = normalize(lod["factory_path"])
                    factory = factory.removesuffix(".mesh").removeprefix("geometries/")
                    extract(f"geometries/{factory}.mesh")
    finally:
        archives.close()
    with plugin.open("rb") as handle:
        plugin_hash = hashlib.file_digest(handle, "sha256").hexdigest()
    report = {
        "source": str(plugin.resolve()), "sourceSize": plugin.stat().st_size,
        "sourceModifiedNs": plugin.stat().st_mtime_ns, "sourceSha256": plugin_hash,
        "converter": {
            "path": str(args.mesh_converter.resolve()),
            "sha256": hashlib.sha256(args.mesh_converter.read_bytes()).hexdigest(),
            "dllSha256": hashlib.sha256(
                args.mesh_converter.with_name("MeshConverter.dll").read_bytes()).hexdigest(),
        },
        "scope": "Starfield.esm standalone slot-36 ARMO/ARMA models; base mesh archives plus MeshesPatch",
        "limitations": [
            "No DLC, mod overrides, template inheritance or object-mod model swaps.",
            "Integrated suits and creature skins occupying additional slots are skipped.",
            "Absent female model fields remain null; no female fallback behavior is assumed.",
            "Includes non-playable armor records when explicit models exist.",
        ],
        "archivesInPrecedenceOrder": [p.name for p in archive_paths],
        "helmets": helmets, "skipped": skipped, "extractedFiles": provenance,
    }
    args.manifest.parent.mkdir(parents=True, exist_ok=True)
    args.manifest.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"Prepared {len(helmets)} helmets, {len(paths)} NIFs, {len(provenance)} files; "
          f"{len(skipped)} records skipped. Manifest: {args.manifest}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data", type=Path, required=True, help="installed Starfield Data directory")
    parser.add_argument("--mesh-converter", type=Path, required=True)
    parser.add_argument("--assets", type=Path, default=ROOT / "authoring/local-assets")
    parser.add_argument("--manifest", type=Path, default=ROOT / "authoring/local/helmets-base-game.json")
    prepare(parser.parse_args())


if __name__ == "__main__":
    main()
