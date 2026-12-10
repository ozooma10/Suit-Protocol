"""Read-only load-order and asset resolution for the installed-helmet fitter.

Form IDs use Starfield's separate full/small/medium master spaces. This
deliberately accepts explicit standalone ARMO/ARMA models, not inherited or
object-mod model swaps.

Record layouts:    https://github.com/TES5Edit/TES5Edit/blob/dev-4.1.6/Core/wbDefinitionsSF1.pas
Master namespaces: https://blog.ortham.net/posts/2024-06-28-load-order-in-starfield/
Implicit plugins:  https://github.com/Ortham/libloadorder/blob/master/src/game_settings.rs
BA2 association:   https://github.com/Mutagen-Modding/Mutagen/blob/dev/Mutagen.Bethesda.Core/Archives/Archive.cs
"""
from __future__ import annotations

import configparser
from dataclasses import dataclass
import hashlib
import json
import mmap
from pathlib import Path
import struct
import zlib

from asset_io import normalize, model_path
from prepare_helmet_survey_assets import subrecords, string_field, HELMET_SLOT


OFFICIAL_PLUGINS = (
    "Starfield.esm", "Constellation.esm", "OldMars.esm", "ShatteredSpace.esm",
    "SFBGS003.esm", "SFBGS004.esm", "SFBGS006.esm", "SFBGS007.esm",
    "SFBGS008.esm", "SFBGS00D.esm", "SFBGS047.esm", "SFBGS050.esm",
)


def safe_relative(value):
    value = normalize(value)
    if not value or value.startswith("/") or ":" in value or "\0" in value or any(
            part in ("", ".", "..") for part in value.split("/")):
        raise ValueError(f"invalid relative asset path: {value!r}")
    return value


def lines(path):
    try:
        text = path.read_text(encoding="utf-8-sig")
    except UnicodeDecodeError:
        text = path.read_text(encoding="cp1252")
    return [line.strip() for line in text.splitlines() if line.strip() and not line.lstrip().startswith("#")]


class DataFiles:
    """Data roots in increasing priority; loose files win over all archives."""
    def __init__(self, roots):
        self.roots = [Path(root).resolve() for root in roots]
        if any(not root.is_dir() for root in self.roots):
            raise FileNotFoundError("all Data roots must exist")
        self.directories = {}

    def _child(self, parent, name):
        if parent not in self.directories:
            self.directories[parent] = {p.name.lower(): p for p in parent.iterdir()} if parent.is_dir() else {}
        return self.directories[parent].get(name)

    def find(self, relative):
        parts = safe_relative(relative).split("/")
        for root in reversed(self.roots):
            path = root
            for part in parts:
                path = self._child(path, part)
                if path is None:
                    break
            if path and path.is_file():
                return path
        return None

    def top_files(self):
        result = {}
        for root in self.roots:
            for path in root.iterdir():
                if path.is_file():
                    result[path.name.lower()] = path
        return result


def mo2_roots(data, profile, mods=None, overwrite=None):
    mo2 = profile.resolve().parent.parent
    mods = mods or mo2 / "mods"
    # MO2 serializes modlist.txt highest priority first.
    enabled = [line[1:] for line in lines(profile / "modlist.txt") if line.startswith("+")]
    roots = [data]
    for name in reversed(enabled):
        if "/" in name or "\\" in name or name in (".", ".."):
            raise ValueError(f"invalid MO2 mod name: {name}")
        roots.append(mods / name)
    overwrite = overwrite or mo2 / "overwrite"
    if overwrite.is_dir():
        roots.append(overwrite)
    return roots


def read_ini(paths):
    config = configparser.ConfigParser(interpolation=None, strict=False)
    for path in paths:
        if path.is_file():
            config.read_string(path.read_text(encoding="utf-8-sig"), source=str(path))
    return config


def enabled_plugins(files, plugins_file, config, ccc=None, explicit=False):
    listed = lines(plugins_file)
    if explicit:
        names = [line.removeprefix("*") for line in listed]
    else:
        names = [name for name in OFFICIAL_PLUGINS if files.find(name)]
        general = dict(config.items("General")) if config.has_section("General") else {}
        test_files = [general.get(f"stestfile{i}", "").strip() for i in range(1, 11)]
        test_files = [name for name in test_files if name and files.find(name)]
        if test_files:
            names.extend(test_files)
        else:
            if ccc and ccc.is_file():
                names.extend(lines(ccc))
            names.extend(line[1:] for line in listed if line.startswith("*"))
    unique = []
    for name in names:
        name = safe_relative(name)
        if "/" in name or Path(name).suffix not in (".esm", ".esp", ".esl"):
            raise ValueError(f"invalid plugin name: {name}")
        if name not in unique:
            unique.append(name)
    return unique


@dataclass
class Plugin:
    name: str
    path: Path
    flags: int
    masters: list[str]

    @property
    def scale(self):
        if self.flags & 0x100 or self.name.endswith(".esl"):
            return "small"
        return "medium" if self.flags & 0x400 else "full"

    def resolve(self, form, plugins):
        prefix = form >> 24
        scale = "small" if prefix == 0xFE else "medium" if prefix == 0xFD else "full"
        index = (form >> 12) & 0xFFF if scale == "small" else (form >> 16) & 0xFF if scale == "medium" else prefix
        mask = 0xFFF if scale == "small" else 0xFFFF if scale == "medium" else 0xFFFFFF
        masters = [name for name in self.masters if plugins[name].scale == scale]
        if index < len(masters):
            return masters[index], form & mask
        # CK can retain full-style local IDs after converting a plugin to a
        # small/medium master. Any index outside that namespace's masters is
        # local; the engine masks it using the owning plugin's actual scale.
        # https://github.com/Ortham/esplugin/issues/42 (June 23 engine check).
        own_mask = 0xFFF if self.scale == "small" else 0xFFFF if self.scale == "medium" else 0xFFFFFF
        return self.name, form & own_mask


def plugin_header(path):
    with path.open("rb") as stream:
        header = stream.read(24)
        if len(header) != 24 or header[:4] != b"TES4":
            raise ValueError(f"not a TES4 plugin: {path}")
        size, flags = struct.unpack_from("<II", header, 4)
        if size > 16 * 1024 * 1024:
            raise ValueError(f"oversized plugin header: {path}")
        payload = stream.read(size)
        if len(payload) != size:
            raise ValueError(f"truncated plugin header: {path}")
        masters = [safe_relative(value.rstrip(b"\0").decode("utf-8")) for tag, value in subrecords(payload) if tag == b"MAST"]
        if len(masters) != len(set(masters)):
            raise ValueError(f"duplicate masters: {path}")
        return Plugin(path.name.lower(), path, flags, masters)


def load_plugins(files, names):
    plugins = {}
    for name in names:
        path = files.find(name)
        if path is None:
            raise FileNotFoundError(f"active plugin not found: {name}")
        plugins[name] = plugin_header(path)
    # Stable dependency order, also covering plugins.txt with a master below its dependent.
    ordered, visiting = [], set()

    def visit(name):
        if name in visiting:
            raise ValueError(f"cyclic plugin masters: {name}")
        if name not in plugins:
            path = files.find(name)
            if path is None:
                raise FileNotFoundError(f"required master not found: {name}")
            plugins[name] = plugin_header(path)
        if name in ordered:
            return
        visiting.add(name)
        for master in plugins[name].masters:
            visit(master)
        visiting.remove(name)
        ordered.append(name)

    for name in names:
        visit(name)
    return [plugins[name] for name in ordered], plugins


def armor_records(plugin):
    """Yield winning-record inputs, including deletions (which suppress a master)."""
    with plugin.path.open("rb") as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
        offset = 0
        while offset < len(data):
            if offset + 24 > len(data):
                raise ValueError(f"truncated record in {plugin.name}")
            tag = data[offset:offset + 4]
            size, flags, form = struct.unpack_from("<III", data, offset + 4)
            if tag == b"GRUP":
                if size < 24 or offset + size > len(data):
                    raise ValueError(f"invalid group in {plugin.name}")
                top = struct.unpack_from("<i", data, offset + 12)[0] == 0
                offset += size if top and data[offset + 8:offset + 12] not in (b"ARMO", b"ARMA") else 24
                continue
            if offset + 24 + size > len(data):
                raise ValueError(f"truncated record data in {plugin.name}")
            if tag in (b"ARMO", b"ARMA"):
                fields = {}
                if not flags & 0x20:
                    payload = data[offset + 24:offset + 24 + size]
                    if flags & 0x40000:
                        expected = struct.unpack_from("<I", payload)[0]
                        payload = zlib.decompress(payload[4:])
                        if len(payload) != expected:
                            raise ValueError(f"decompressed record size mismatch in {plugin.name}")
                    for key, value in subrecords(payload):
                        fields.setdefault(key, []).append(value)
                yield form, tag, fields, bool(flags & 0x20)
            offset += 24 + size


def installed_helmets(ordered, plugins):
    records = {}
    for plugin in ordered:
        for form, tag, fields, deleted in armor_records(plugin):
            records[plugin.resolve(form, plugins)] = (plugin, tag, fields, deleted)
    helmets, skipped = [], []
    for key, (plugin, tag, fields, deleted) in sorted(records.items()):
        slots = fields.get(b"BO64", [b"\0" * 8])[0]
        if tag != b"ARMO" or deleted or len(slots) != 8 or not struct.unpack("<Q", slots)[0] & HELMET_SLOT:
            continue
        label = {"form": f"{key[0]}|{key[1]:06X}", "editorId": string_field(fields, b"EDID"), "winner": plugin.name}
        ground = string_field(fields, b"MOD2")
        addons = []
        for value in fields.get(b"MODL", []):
            if len(value) != 4:
                raise ValueError(f"invalid ARMA reference in {label['form']}")
            addon_key = plugin.resolve(struct.unpack("<I", value)[0], plugins)
            addon = records.get(addon_key)
            if addon and addon[1] == b"ARMA" and not addon[3]:
                addon_slots = addon[2].get(b"BO64", [b"\0" * 8])[0]
                if len(addon_slots) == 8 and struct.unpack("<Q", addon_slots)[0] & HELMET_SLOT:
                    addons.append((addon_key, addon[2]))
        reason = None
        if struct.unpack("<Q", slots)[0] != HELMET_SLOT:
            reason = "integrated/multiple-slot armor"
        elif not ground or len(addons) != 1:
            reason = f"requires explicit ground model and one helmet addon (found {len(addons)})"
        elif b"TNAM" in fields:
            reason = "template armor requires manual review"
        if reason:
            skipped.append({**label, "reason": reason})
            continue
        addon_key, addon = addons[0]
        male, female = string_field(addon, b"MOD2"), string_field(addon, b"MOD3")
        if not male and not female:
            skipped.append({**label, "reason": "no explicit worn model"})
            continue
        helmets.append({**label, "ground": model_path(ground), "wornMale": model_path(male) if male else None,
                        "wornFemale": model_path(female) if female else None,
                        "addon": f"{addon_key[0]}|{addon_key[1]:06X}"})
    return helmets, skipped


class InstalledAssets:
    def __init__(self, files):
        self.files, self.archives, self.entries = files, [], {}
        self.ambiguous = set()

    def add_archive(self, path, unordered_group=None):
        stream = path.open("rb")
        try:
            data = mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ)
        except Exception:
            stream.close()
            raise
        self.archives.append((stream, data))
        if len(data) < 24:
            raise ValueError(f"truncated archive: {path}")
        magic, version, kind, count, names = struct.unpack_from("<4sI4sIQ", data)
        if magic != b"BTDX":
            raise ValueError(f"not a BA2: {path}")
        if kind != b"GNRL":
            return  # Texture archives cannot supply NIF/mesh data.
        if version not in (1, 2, 3):
            raise ValueError(f"unsupported GNRL version {version}: {path}")
        base = {1: 24, 2: 32, 3: 36}[version]
        if base + count * 36 > len(data):
            raise ValueError(f"truncated BA2 index: {path}")
        for index in range(count):
            if names + 2 > len(data):
                raise ValueError(f"truncated BA2 names: {path}")
            length = struct.unpack_from("<H", data, names)[0]
            names += 2
            if names + length > len(data):
                raise ValueError(f"truncated BA2 name: {path}")
            name = safe_relative(data[names:names + length].decode("utf-8"))
            names += length
            if name.endswith((".nif", ".mesh")):
                previous = self.entries.get(name)
                if previous and unordered_group is not None and previous[3] == unordered_group:
                    self.ambiguous.add(name)
                else:
                    self.ambiguous.discard(name)
                self.entries[name] = (data, base + index * 36, path, unordered_group)

    def read(self, name):
        name = safe_relative(name)
        loose = self.files.find(name)
        if loose:
            blob, source = loose.read_bytes(), str(loose)
        else:
            if name in self.ambiguous:
                raise ValueError(f"ambiguous order between one plugin's archives for {name}; supply --archives")
            if name not in self.entries:
                raise FileNotFoundError(f"installed asset missing: {name}")
            data, offset, path, _ = self.entries[name]
            _, _, _, _, start, packed, unpacked, _ = struct.unpack_from("<I4sIIQIII", data, offset)
            if start + (packed or unpacked) > len(data):
                raise ValueError(f"BA2 entry outside archive: {name}")
            blob = data[start:start + (packed or unpacked)]
            if packed:
                blob = zlib.decompress(blob)
            if len(blob) != unpacked:
                raise ValueError(f"BA2 size mismatch: {name}")
            source = str(path)
        return blob, {"path": name, "source": source, "sha256": hashlib.sha256(blob).hexdigest()}

    def close(self):
        for stream, data in self.archives:
            data.close()
            stream.close()


def configured_archives(config):
    archive = dict(config.items("Archive")) if config.has_section("Archive") else {}
    names = []
    for key in ("sresourcestartuparchivelist", "sresourcearchivelist", "sresourcearchivelist2", "sresourcearchivememorycachelist"):
        names.extend(name.strip() for name in archive.get(key, "").split(",") if name.strip())
    return names


def archive_paths(files, ordered, config, explicit=None):
    if explicit:
        names = lines(explicit)
    else:
        names = configured_archives(config)
        all_files = files.top_files()
        for plugin in ordered:
            stem = Path(plugin.name).stem
            names.extend(name for name in sorted(all_files) if name.endswith(".ba2") and (
                name == stem + ".ba2" or name.startswith(stem + " - ")) and name not in {n.lower() for n in names})
    paths = []
    for name in names:
        path = files.find(name)
        if path is None:
            if explicit:
                raise FileNotFoundError(f"explicit archive not found: {name}")
            # Stock INIs can name optional/uninstalled archives (ShadersBeta).
            # A required NIF/mesh still fails closed when resolving that pair.
            continue
        if path not in paths:
            paths.append(path)
    return paths


def extract_model(source, model, root, converter):
    """Extract exactly the resolved NIF and its LOD0 dependencies, never basename guesses."""
    provenance = []

    def extract(name):
        name = safe_relative(name)
        blob, receipt = source.read(name)
        relative = "nif/" + name.removeprefix("meshes/") if name.startswith("meshes/") else name
        target = root / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(blob)
        provenance.append(receipt)
        return target

    nif = extract("meshes/" + model_path(model))
    parsed = json.loads(converter.ImportNifAsJson(str(nif), False, ""))
    for geometry in parsed.get("geometries", []):
        if geometry.get("use_internal_geom_data"):
            continue
        for lod in geometry.get("geo_mesh_lod", [])[:1]:
            factory = normalize(lod["factory_path"]).removesuffix(".mesh").removeprefix("geometries/")
            extract("geometries/" + factory + ".mesh")
    return provenance
