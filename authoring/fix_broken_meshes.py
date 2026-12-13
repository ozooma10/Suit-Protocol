"""Recover missing, hashed Starfield .mesh paths using the player's game archives."""
import argparse
from collections import defaultdict
import hashlib
from pathlib import Path
import re
import struct
import shutil
import sys
import tempfile
import zipfile
import zlib

HASH = rb"[0-9a-f]{20}[\\/][0-9a-f]{20}"
PATH = re.compile(HASH, re.I)
# Starfield external geometry slot: present, indices, vertices, flags, path length, path.
SLOT = re.compile(rb"\x01(.{12})\x29\0\0\0(" + HASH + rb")", re.I | re.S)
MAX_SIZE = 128 << 20


def key(raw):
    return raw.lower().replace(b"\\", b"/")


def read_map(path):
    result = {}
    with path.open("rb") as stream:
        if stream.readline().strip() != b"old_mesh_path:new_mesh_path":
            raise ValueError("Expected sf_mesh_map_1_11_33.v2.txt")
        for line, raw in enumerate(stream, 2):
            old, sep, new = key(raw.strip()).partition(b":")
            if not sep or not PATH.fullmatch(old) or (new and not PATH.fullmatch(new)):
                raise ValueError(f"Invalid path at map line {line}")
            if result.setdefault(old, new) != new:
                raise ValueError(f"Ambiguous path at map line {line}")
    return result


def archive_entries(path):
    """Yield GNRL names and record locations. Do not unpack arbitrary archive paths."""
    with path.open("rb") as stream:
        magic, ver, kind, count, table = struct.unpack("<4sI4sIQ", stream.read(24))
        if magic != b"BTDX":
            raise ValueError(f"Invalid BA2 {path}")
        if kind == b"DX10":
            return
        start = {1: 24, 2: 32, 3: 36}.get(ver)
        size = path.stat().st_size
        if kind != b"GNRL" or not start or not start + 36 * count <= table <= size:
            raise ValueError(f"Unsupported BA2 or missing name table in {path}")
        stream.seek(table)
        for i in range(count):
            length, = struct.unpack("<H", stream.read(2))
            name = stream.read(length)
            if len(name) != length:
                raise ValueError(f"Truncated names in {path}")
            yield key(name), (path, start + 36 * i)


def extract(record):
    path, offset = record
    with path.open("rb") as stream:
        stream.seek(offset + 16)
        pos, packed, size = struct.unpack("<QII", stream.read(16))
        if max(size, packed) > MAX_SIZE or pos + (packed or size) > path.stat().st_size:
            raise ValueError(f"Invalid or oversized record in {path}")
        stream.seek(pos)
        data = stream.read(packed or size)
        if packed:
            decoder = zlib.decompressobj()
            data = decoder.decompress(data, size + 1)
            if not decoder.eof:
                raise ValueError(f"Unsupported compression or invalid data in {path}")
        if len(data) != size:
            raise ValueError(f"Size mismatch in {path}")
        return data


def references(nif):
    if nif.startswith(b"Gamebryo File Format, Version 20.2.0.7\n") and b"BSGeometry" in nif:
        for match in SLOT.finditer(nif):
            indices, vertices, _ = struct.unpack("<III", match[1])
            if indices and vertices and not indices % 3:
                yield key(match[2]), (indices, vertices)


def scan(data, mods):
    paths = defaultdict(set)
    existing = set()
    sources = {}
    archives = set(data.glob("*.ba2"))
    selected = set()

    def inspect(nif):
        for old, counts in references(nif):
            paths[old].add(counts)

    for root in mods:
        if not root.is_dir():
            raise ValueError(f"Expected an extracted mod folder containing meshes/ or BA2 files: {root}")
        selected.update(root.glob("*.ba2"))
        for path in (root / "meshes").rglob("*.nif"):
            if path.stat().st_size > MAX_SIZE:
                raise ValueError(f"Oversized NIF {path}")
            inspect(path.read_bytes())

    for path in sorted(archives | selected):
        vanilla = path in archives and re.fullmatch(r"Starfield - Meshes(?:[0-9]+|Patch)\.ba2", path.name, re.I)
        for name, record in archive_entries(path):
            if name.startswith(b"geometries/") and name.endswith(b".mesh"):
                geometry = name[11:-5]
                existing.add(geometry)
                if vanilla:
                    sources[geometry] = record
            elif path in selected and name.startswith(b"meshes/") and name.endswith(b".nif"):
                inspect(extract(record))

    for old in paths:
        relative = "geometries/" + old.decode() + ".mesh"
        if any((root / relative).is_file() for root in (data, *mods)):
            existing.add(old)
    return paths, existing, sources


def check_mesh(blob, target, expected):
    if hashlib.sha1(blob).hexdigest().encode() != target.replace(b"/", b""):
        return "target content does not match its hash"
    if len(blob) < 20:
        return "short mesh header"
    version, indices = struct.unpack_from("<II", blob)
    if version != 2 or 20 + indices * 2 > len(blob):
        return "unexpected mesh format"
    vertices, = struct.unpack_from("<I", blob, 16 + indices * 2)
    if expected != {(indices, vertices)}:
        return "index or vertex counts differ"


def repairs(paths, existing, sources, mapping):
    for old in sorted(paths.keys() - existing):
        target = mapping.get(old)
        if not target:
            yield old, None, "no verified mapping"
        elif target not in sources:
            yield old, None, "target absent from base archives"
        else:
            blob = extract(sources[target])
            yield old, blob, check_mesh(blob, target, paths[old])


def run(data, mods, map_path, output):
    if output and output.exists():
        raise FileExistsError(f"Use a new ZIP name, already exists: {output}")
    mapping = read_map(map_path)
    paths, existing, sources = scan(data, mods)
    if not sources:
        raise ValueError("Cannot find Starfield mesh archives under the supplied Data folder")
    count = skipped = 0
    with tempfile.TemporaryDirectory(dir=output.parent if output else None) as temp:
        staging = Path(temp) / "aliases.zip"
        with zipfile.ZipFile(staging, "x", zipfile.ZIP_DEFLATED) as archive:
            for old, blob, error in repairs(paths, existing, sources, mapping):
                if error:
                    print("SKIP", old.decode(), error)
                    skipped += 1
                    continue
                print("MATCH", old.decode(), "->", mapping[old].decode())
                if output:
                    archive.writestr("geometries/" + old.decode() + ".mesh", blob)
                count += 1
        if output and count:
            with staging.open("rb") as source, output.open("xb") as dest:
                shutil.copyfileobj(source, dest)
    print(f"{len(paths)} distinct hashed paths, {len(paths.keys() & existing)} supplied, "
          f"{count} matched, {skipped} unresolved")
    if output and count:
        print("Local use only. Created", output)
    return 2 if skipped else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data", type=Path, required=True, help="Starfield Data folder")
    parser.add_argument("--map", type=Path, required=True, help="JMPZ11 sf_mesh_map_1_11_33.v2.txt")
    parser.add_argument("--output", type=Path, help="new local ZIP path (default is audit only)")
    parser.add_argument("mods", type=Path, nargs="+", help="mod roots containing meshes/ or BA2 files")
    args = parser.parse_args()
    try:
        return run(args.data, args.mods, args.map, args.output)
    except (ValueError, OSError, struct.error, zlib.error) as exc:
        print("Cannot complete scan:", exc, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
