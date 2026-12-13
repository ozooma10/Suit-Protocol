"""Synthetic files only. No installed game or community mapping needed."""
from contextlib import redirect_stdout
import hashlib
import io
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import zipfile
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "authoring"))
import fix_broken_meshes as repair


OLD = b"a" * 20 + b"/" + b"b" * 20
MESH = struct.pack("<II3HfII", 2, 3, 0, 1, 2, 1.0, 0, 3) + bytes(18)
DIGEST = hashlib.sha1(MESH).hexdigest().encode()
NEW = DIGEST[:20] + b"/" + DIGEST[20:]
HEADER = b"Gamebryo File Format, Version 20.2.0.7\nBSGeometry"


def slot(old=OLD, verts=3):
    return struct.pack("<BIIII", 1, 3, verts, 64, len(old)) + old


def ba2(path, files):
    names, records, blobs = bytearray(), bytearray(), bytearray()
    start = 32 + len(files) * 36
    for name, data in files.items():
        packed = zlib.compress(data)
        records += bytes(16) + struct.pack("<QIII", start + len(blobs), len(packed), len(data), 0)
        blobs += packed
        names += struct.pack("<H", len(name)) + name
    header = struct.pack("<4sI4sIQQ", b"BTDX", 2, b"GNRL", len(files), start + len(blobs), 1)
    path.write_bytes(header + records + blobs + names)


class MeshRecoveryTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        self.data, self.mod = root / "Data", root / "Mod"
        self.data.mkdir()
        self.nif = self.mod / "meshes" / "example.nif"
        self.nif.parent.mkdir(parents=True)
        self.nif.write_bytes(HEADER + slot(OLD.upper().replace(b"/", b"\\")))
        self.map = root / "map.txt"
        self.map.write_bytes(b"old_mesh_path:new_mesh_path\n" + OLD + b":" + NEW + b"\n")
        self.output = root / "result.zip"
        self.source = self.data / "Starfield - Meshes01.ba2"
        ba2(self.source, {b"geometries/" + NEW + b".mesh": MESH})

    def generate(self, dry=False):
        with redirect_stdout(io.StringIO()):
            return repair.run(self.data, [self.mod], self.map, None if dry else self.output)

    def test_mixed_archive_and_loose_duplicate(self):
        original = self.nif.read_bytes()
        ba2(self.mod / "Example.ba2", {b"meshes/other.nif": HEADER + slot()})
        self.assertEqual(self.generate(dry=True), 0)
        self.assertFalse(self.output.exists())
        self.assertEqual(self.generate(), 0)
        with zipfile.ZipFile(self.output) as archive:
            name = "geometries/" + OLD.decode() + ".mesh"
            self.assertEqual(archive.namelist(), [name])
            self.assertEqual(archive.read(name), MESH)
        self.assertEqual(self.nif.read_bytes(), original)
        with self.assertRaises(FileExistsError):
            self.generate()

    def test_archived_nif_and_blank_mapping(self):
        self.nif.write_bytes(HEADER + OLD)
        ba2(self.mod / "Example.ba2", {b"meshes/other.nif": HEADER + slot()})
        self.map.write_bytes(self.map.read_bytes().replace(NEW, b""))
        self.assertEqual(self.generate(), 2)
        self.assertFalse(self.output.exists())

    def test_keep_existing_loose_and_archived_paths(self):
        old = b"geometries/" + OLD + b".mesh"
        loose = self.mod / old.decode()
        loose.parent.mkdir(parents=True)
        loose.write_bytes(b"custom")
        self.assertEqual(self.generate(), 0)
        self.assertFalse(self.output.exists())
        loose.unlink()
        ba2(self.mod / "Example.ba2", {old: b"custom"})
        self.assertEqual(self.generate(), 0)
        self.assertFalse(self.output.exists())

    def test_skip_unsafe_replacements(self):
        self.nif.write_bytes(HEADER + slot() + slot(verts=6))
        self.assertEqual(self.generate(), 2)
        self.nif.write_bytes(HEADER + slot())
        ba2(self.source, {b"geometries/" + NEW + b".mesh": MESH + b"corrupt"})
        self.assertEqual(self.generate(), 2)
        ba2(self.source, {b"geometries/custom.mesh": MESH})
        self.assertEqual(self.generate(), 2)
        self.assertFalse(self.output.exists())

    def test_reject_ambiguous_or_non_hash_map(self):
        contents = self.map.read_bytes()
        for row in (OLD + b":" + OLD, b"../path:" + NEW):
            self.map.write_bytes(contents + row)
            with self.assertRaises(ValueError):
                self.generate()

    def test_skip_named_paths_and_unframed_hash(self):
        self.nif.write_bytes(HEADER + slot(b"Custom/Helmet") + OLD)
        self.assertEqual(self.generate(), 0)
        self.assertFalse(self.output.exists())
