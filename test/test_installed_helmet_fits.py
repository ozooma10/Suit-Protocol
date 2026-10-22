"""Synthetic installed mods exercise records, assets, fitting and cache invalidation."""
import configparser
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import zlib

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "authoring"))
import installed_helmet_assets as installed
import fit_installed_helmets as fitting


def sub(tag, blob):
    if isinstance(blob, str):
        blob = blob.encode() + b"\0"
    return tag + struct.pack("<H", len(blob)) + blob


def record(tag, form, payload, flags=0):
    if flags & 0x40000:
        payload = struct.pack("<I", len(payload)) + zlib.compress(payload)
    return struct.pack("<4sIIIIHH", tag, len(payload), flags, form, 0, 0, 0) + payload


def plugin(path, masters=(), records=(), flags=0):
    header = b"".join(sub(b"MAST", name) for name in masters)
    path.write_bytes(record(b"TES4", 0, header, flags) + b"".join(records))


def addon(form, male="custom/helmet_m.nif", female="", flags=0):
    payload = sub(b"BO64", struct.pack("<Q", installed.HELMET_SLOT)) + sub(b"MOD2", male)
    if female:
        payload += sub(b"MOD3", female)
    return record(b"ARMA", form, payload, flags)


def armor(form, arma, ground="custom/helmet_go.nif", slots=installed.HELMET_SLOT):
    return record(b"ARMO", form, sub(b"EDID", "TestHelmet") + sub(b"MOD2", ground) +
                  sub(b"BO64", struct.pack("<Q", slots)) + sub(b"MODL", struct.pack("<I", arma)))


def archive(path, entries, version=3, compressed=True):
    base = {1: 24, 2: 32, 3: 36}[version]
    offset = base + len(entries) * 36
    records, blobs, names = [], [], []
    for name, data in entries.items():
        blob = zlib.compress(data) if compressed else data
        records.append(struct.pack("<I4sIIQIII", 0, b"nif\0", 0, 0, offset,
                                   len(blob) if compressed else 0, len(data), 0))
        blobs.append(blob)
        offset += len(blob)
        name = name.encode()
        names.append(struct.pack("<H", len(name)) + name)
    header = struct.pack("<4sI4sIQ", b"BTDX", version, b"GNRL", len(entries), offset)
    path.write_bytes(header + bytes(base - len(header)) + b"".join(records + blobs + names))


class Converter:
    def ImportNifAsJson(self, path, *args):
        return Path(path).read_text()


def model(points, worn=False):
    obj = "\n".join("v " + " ".join(map(str, p)) for p in points)
    geometry = {"use_internal_geom_data": True, "geo_mesh_lod": [{"mesh_data": {
        "obj_content": obj, "vertex_weights": [[[0, 1]] for _ in points]}}],
        "has_skin": worn, "bone_names": ["C_Head"] if worn else [],
        "bone_infos": [{"matrix": np.eye(4).tolist()}] if worn else []}
    return json.dumps({"geometries": [geometry], "children": [{"geometry_index": 0}]}).encode()


class InstalledHelmetTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def test_full_small_medium_master_spaces_and_winning_override(self):
        plugin(self.root / "Base.esm", records=[addon(0x800), armor(0x801, 0x800)])
        plugin(self.root / "Small.esm", ["Base.esm"], [addon(0xFE000800)], flags=0x100)
        plugin(self.root / "Medium.esm", ["Base.esm"], [addon(0xFD000800)], flags=0x400)
        plugin(self.root / "Patch.esm", ["Base.esm", "Small.esm", "Medium.esm"], [
            addon(0x800, female="custom/female.nif", flags=0x40000),
            armor(0x01000802, 0xFE000800), armor(0x01000803, 0xFD000800)])
        files = installed.DataFiles([self.root])
        ordered, plugins = installed.load_plugins(files, ["base.esm", "small.esm", "medium.esm", "patch.esm"])
        helmets, skipped = installed.installed_helmets(ordered, plugins)
        self.assertFalse(skipped)
        by_form = {h["form"]: h for h in helmets}
        self.assertEqual(by_form["base.esm|000801"]["wornFemale"], "custom/female.nif")
        self.assertEqual(by_form["patch.esm|000802"]["addon"], "small.esm|000800")
        self.assertEqual(by_form["patch.esm|000803"]["addon"], "medium.esm|000800")

    def test_deleted_overrides_and_integrated_armor_are_not_revived(self):
        plugin(self.root / "Base.esm", records=[addon(0x800), armor(0x801, 0x800),
            armor(0x802, 0x800, slots=installed.HELMET_SLOT | 1)])
        plugin(self.root / "Patch.esm", ["Base.esm"], [record(b"ARMO", 0x801, b"", 0x20)])
        ordered, plugins = installed.load_plugins(installed.DataFiles([self.root]), ["patch.esm"])
        helmets, skipped = installed.installed_helmets(ordered, plugins)
        self.assertFalse(helmets)
        self.assertEqual(len(skipped), 1)
        self.assertEqual([p.name for p in ordered], ["base.esm", "patch.esm"])

    def test_ck_converted_small_master_full_style_local_ids(self):
        # Published UC Pilot Raised 1.02: small master with full/small/medium
        # dependencies, but its new ARMO/ARMA records still start with 01.
        plugin(self.root / "Base.esm")
        plugin(self.root / "Kiosks.esm", ["Base.esm"], flags=0x100)
        plugin(self.root / "Medium.esm", ["Base.esm"], flags=0x400)
        plugin(self.root / "Helmet.esm", ["Base.esm", "Kiosks.esm", "Medium.esm"],
               [addon(0x0100081B), armor(0x01000818, 0x0100081B)], flags=0x100)
        plugin(self.root / "Patch.esm", ["Base.esm", "Helmet.esm"],
               [addon(0xFE00081B, male="patched/helmet.nif")])
        ordered, plugins = installed.load_plugins(installed.DataFiles([self.root]), ["patch.esm"])
        helmets, skipped = installed.installed_helmets(ordered, plugins)
        self.assertFalse(skipped)
        self.assertEqual(len(helmets), 1)
        self.assertEqual(helmets[0]["form"], "helmet.esm|000818")
        self.assertEqual(helmets[0]["addon"], "helmet.esm|00081B")
        self.assertEqual(helmets[0]["wornMale"], "patched/helmet.nif")

    def test_unmatched_form_index_uses_owner_scale_mask(self):
        full = installed.Plugin("base.esm", self.root / "Base.esm", 0, [])
        for flags, expected in ((0, 0x051808), (0x400, 0x1808), (0x100, 0x808)):
            owner = installed.Plugin("owner.esm", self.root / "Owner.esm", flags, [full.name])
            plugins = {full.name: full, owner.name: owner}
            self.assertEqual(owner.resolve(0x02051808, plugins), (owner.name, expected))
            self.assertEqual(owner.resolve(0x00051808, plugins), (full.name, 0x051808))

    def test_asterisk_activation_does_not_enable_disabled_mods(self):
        (self.root / "plugins.txt").write_text("# comment\n*Enabled.esm\nDisabled.esm\n")
        names = installed.enabled_plugins(installed.DataFiles([self.root]), self.root / "plugins.txt", configparser.ConfigParser())
        self.assertEqual(names, ["enabled.esm"])

    def test_archive_order_then_loose_override_and_path_rejection(self):
        first, last = self.root / "first.ba2", self.root / "last.ba2"
        archive(first, {"meshes/custom/helmet.nif": b"first"}, version=1)
        archive(last, {"meshes/custom/helmet.nif": b"last"}, version=3, compressed=False)
        assets = installed.InstalledAssets(installed.DataFiles([self.root]))
        self.addCleanup(assets.close)
        assets.add_archive(first)
        assets.add_archive(last)
        self.assertEqual(assets.read("Meshes\\Custom\\Helmet.nif")[0], b"last")
        loose = self.root / "meshes/custom/helmet.nif"
        loose.parent.mkdir(parents=True)
        loose.write_bytes(b"loose")
        assets.files = installed.DataFiles([self.root])
        self.assertEqual(assets.read("meshes/custom/helmet.nif")[0], b"loose")
        with self.assertRaises(ValueError):
            assets.read("meshes/../../escape.nif")

    def test_mo2_priority_and_overwrite(self):
        data, mo2 = self.root / "Data", self.root / "MO2"
        profile = mo2 / "profiles/Test"
        for folder in (data, profile, mo2 / "mods/Low", mo2 / "mods/High", mo2 / "overwrite"):
            folder.mkdir(parents=True)
        (profile / "modlist.txt").write_text("+High\n-Disabled\n+Low\n")
        for folder in (data, mo2 / "mods/Low", mo2 / "mods/High"):
            (folder / "test.nif").write_text(folder.name)
        roots = installed.mo2_roots(data, profile)
        self.assertEqual(installed.DataFiles(roots).find("test.nif").read_text(), "High")
        (mo2 / "overwrite/test.nif").write_text("Overwrite")
        self.assertEqual(installed.DataFiles(roots).find("test.nif").read_text(), "Overwrite")

    def test_ambiguous_same_plugin_archives_require_explicit_order(self):
        first, last = self.root / "Mod - Main.ba2", self.root / "Mod - Meshes.ba2"
        archive(first, {"meshes/custom/helmet.nif": b"first"})
        archive(last, {"meshes/custom/helmet.nif": b"last"})
        assets = installed.InstalledAssets(installed.DataFiles([self.root]))
        self.addCleanup(assets.close)
        assets.add_archive(first, "mod.esm")
        assets.add_archive(last, "mod.esm")
        with self.assertRaisesRegex(ValueError, "ambiguous order"):
            assets.read("meshes/custom/helmet.nif")
        # An authoritative later archive (explicit order/another plugin) resolves it.
        assets.add_archive(last)
        self.assertEqual(assets.read("meshes/custom/helmet.nif")[0], b"last")

    def make_models(self):
        points = np.random.default_rng(12).normal(size=(125, 3)) * .1
        folder = self.root / "meshes/custom"
        folder.mkdir(parents=True)
        (folder / "helmet_go.nif").write_bytes(model(points))
        (folder / "helmet_m.nif").write_bytes(model(points + [.02, .03, -.01], True))
        (folder / "helmet_f.nif").write_bytes(model(points + [.04, .02, -.03], True))
        return points, folder

    def test_fit_unknown_male_female_models_cache_and_same_path_replacement(self):
        points, folder = self.make_models()
        helmets = [{"form": "mod.esm|000801", "ground": "custom/helmet_go.nif",
                    "wornMale": "custom/helmet_m.nif", "wornFemale": "custom/helmet_f.nif"}]
        source = installed.InstalledAssets(installed.DataFiles([self.root]))
        self.addCleanup(source.close)

        def fit():
            return fitting.fit_models(helmets, source, Converter(), self.root / "cache", {"version": 1}, np.eye(4))

        fits, report, hits = fit()
        self.assertEqual(hits, 0)
        self.assertFalse(any(row["cacheHit"] for row in report))
        by_worn = {f["worn"]: f for f in fits}
        np.testing.assert_allclose(by_worn["custom/helmet_m.nif"]["translation"], [.02, .03, -.01], atol=1e-10)
        np.testing.assert_allclose(by_worn["custom/helmet_f.nif"]["translation"], [.04, .02, -.03], atol=1e-10)
        with patch.object(fitting, "fit_pair", side_effect=AssertionError("cache miss")):
            self.assertEqual(fit()[2], 2)
        next((self.root / "cache").glob("*.json")).write_text("[]")
        self.assertEqual(fit()[2], 1)  # Corruption recomputes, not a fatal scan error.
        # Worn geometry changed at the same path: invalidate only that pair.
        (folder / "helmet_f.nif").write_bytes(model(points * 2, True))
        fits, _, hits = fit()
        self.assertEqual(hits, 1)
        self.assertTrue(next(f for f in fits if f["worn"].endswith("_f.nif"))["disabled"])

    def test_pipeline_discovers_modded_records_and_publishes_runtime_file(self):
        self.make_models()
        plugin(self.root / "Helmet.esm", records=[addon(0x800, female="custom/helmet_f.nif"), armor(0x801, 0x800)])
        order = self.root / "loadorder.txt"
        order.write_text("Helmet.esm\n")
        converter = self.root / "MeshConverter.py"
        converter.write_text("# test converter identity")
        converter.with_suffix(".dll").write_bytes(b"test")
        args = fitting.parser().parse_args(["--data", str(self.root), "--load-order", str(order),
            "--mesh-converter", str(converter), "--output", str(self.root / "Output"),
            "--cache", str(self.root / "cache"), "--report", str(self.root / "report.json")])
        with patch.object(fitting, "load_converter", return_value=Converter()):
            report = fitting.run(args)
        output = self.root / "Output" / fitting.FIT_RELATIVE
        result = json.loads(output.read_text())
        self.assertEqual(report["summary"]["supportedPairs"], 2)
        self.assertEqual(result["reference"], "constellation-v1")
        self.assertEqual(len(result["fits"]), 2)
        before = output.read_bytes()
        # Fatal load-order errors must leave the previous usable output intact.
        order.write_text("Missing.esm\n")
        with self.assertRaises(FileNotFoundError):
            fitting.run(args)
        self.assertEqual(output.read_bytes(), before)

    def test_nonrigid_or_approximate_results_cannot_be_published(self):
        fit = {"method": "approximate", "residual": {"kind": "nearest", "maxMm": .001},
               "vertices": {"fitted": 1000}, "headFromGround": np.eye(4)}
        with self.assertRaises(ValueError):
            fitting.correction("a.nif", "b.nif", fit, np.eye(4))
        fit.update(method="exact", residual={"kind": "vertex-to-vertex", "maxMm": .001})
        fit["headFromGround"][0, 0] = 2
        with self.assertRaises(ValueError):
            fitting.correction("a.nif", "b.nif", fit, np.eye(4))

    def test_degenerate_geometry_is_not_an_exact_fit(self):
        geometry = {"name": "test", "matPath": "test.mat", "mesh": "test.mesh",
                    "positions": np.ones((125, 3)), "modelPositions": np.ones((125, 3)),
                    "head": {"weight": np.ones(125), "matrix": np.eye(4)}}
        ground = {"path": Path("ground.nif"), "geometries": [{**geometry, "head": None}], "warnings": []}
        worn = {"path": Path("worn.nif"), "geometries": [geometry], "warnings": []}
        with self.assertRaisesRegex(ValueError, "no exact"):
            fitting.fit_pair(ground, worn, .1, np.eye(4), exact_only=True)


if __name__ == "__main__":
    unittest.main()
