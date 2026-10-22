"""Geometry acceptance uses independent layouts and adversarial shapes."""
import copy
import json
from pathlib import Path
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "authoring"))
from geometric_helmet_fit import fit_geometric_pair
from fit_installed_helmets import correction, fit_models
from installed_helmet_assets import DataFiles, InstalledAssets
from rigid_math import apply, rigid, rotation_from_quaternion
from test_installed_helmet_fits import Converter, model as nif_model


def geometry(points, worn=False, name="shell", material="shell.mat"):
    return {"name": name, "matPath": material, "mesh": name + ".mesh", "positions": points,
            "modelPositions": points, "nodeMatrix": np.eye(4), "normals": np.zeros_like(points),
            "head": {"matrix": np.eye(4), "weight": np.ones(len(points))} if worn else None}


def model(*geometries):
    return {"path": Path("synthetic.nif"), "geometries": list(geometries), "warnings": []}


class GeometricHelmetTests(unittest.TestCase):
    def setUp(self):
        self.rng = np.random.default_rng(42)
        self.points = self.rng.normal(size=(650, 3)) * [.06, .09, .12]
        self.pose = rigid(rotation_from_quaternion([.8, .2, -.3, .4]), [.037, -.021, .046])
        # Different indexing and UV seam counts, with exporter rounding noise.
        self.target = apply(self.pose, self.points[self.rng.permutation(len(self.points))])
        self.target += self.rng.normal(size=self.target.shape) * 1e-5
        self.target = np.concatenate([self.target, self.target[:100]])

    def test_reindexed_split_vertices_recover_pose_without_reference(self):
        result = fit_geometric_pair(model(geometry(self.points)), model(geometry(self.target, True)))
        error = np.linalg.norm(apply(result["headFromGround"], self.points) - apply(self.pose, self.points), axis=1)
        self.assertLess(error.max(), 1e-5)
        self.assertEqual(result["method"], "geometric")
        self.assertGreater(result["quality"]["groundCoverageWithin2mm"], .99)
        output = correction("a.nif", "b.nif", result, np.eye(4))
        self.assertEqual(output["method"], "geometric")
        self.assertIn("quality", output)

    def test_scale_reflection_and_untrimmed_outlier_are_rejected(self):
        variants = [self.points * 1.25, self.points * [-1, 1, 1], self.points.copy()]
        variants[-1][0] += [0, 0, .07]
        for target in variants:
            with self.subTest(target=target[0]), self.assertRaisesRegex(ValueError, "no acceptable geometric"):
                fit_geometric_pair(model(geometry(self.points)), model(geometry(apply(self.pose, target), True)), self.pose)

    def test_symmetric_shell_rejects_competing_valid_orientations(self):
        coords = np.linspace(-.1, .1, 7)
        points = np.array([(x, y, z) for x in coords for y in coords for z in coords])
        with self.assertRaisesRegex(ValueError, "ambiguous"):
            fit_geometric_pair(model(geometry(points)), model(geometry(points[::-1], True)))

    def test_accessory_displacement_cannot_hide_in_shell_average(self):
        accessory = self.rng.normal(size=(40, 3)) * .002 + [.5, .1, .2]
        ground = model(geometry(self.points), geometry(accessory, name="lamp", material="lamp.mat"))
        worn = model(geometry(self.target, True), geometry(apply(self.pose, accessory + [.03, 0, 0]), True,
                                                        name="lamp", material="lamp.mat"))
        with self.assertRaisesRegex(ValueError, "rigid piece"):
            fit_geometric_pair(ground, worn, self.pose)

    def test_partial_overlap_cannot_explain_large_extra_ground_geometry(self):
        extra = self.rng.normal(size=(1000, 3)) * .03 + [.6, 0, 0]
        with self.assertRaises(ValueError):
            fit_geometric_pair(model(geometry(np.concatenate([self.points, extra]))),
                               model(geometry(self.target, True)), self.pose)

    def test_degenerate_and_warning_inputs_are_rejected(self):
        flat = self.points.copy()
        flat[:, 2] = 0
        with self.assertRaisesRegex(ValueError, "spread"):
            fit_geometric_pair(model(geometry(flat)), model(geometry(flat, True)))
        worn = model(geometry(self.target, True))
        worn["warnings"] = ["unhandled skin scale"]
        with self.assertRaisesRegex(ValueError, "conversion needs review"):
            fit_geometric_pair(model(geometry(self.points)), worn)

    def test_publication_rechecks_geometric_quality(self):
        fit = fit_geometric_pair(model(geometry(self.points)), model(geometry(self.target, True)))
        for field, value in (("poseDisagreementMm", 3), ("groundCoverageWithin2mm", .5)):
            changed = copy.deepcopy(fit)
            changed["quality"][field] = value
            with self.assertRaises(ValueError):
                correction("a.nif", "b.nif", changed, np.eye(4))
        fit["headFromGround"][0, 0] *= 2
        with self.assertRaises(ValueError):
            correction("a.nif", "b.nif", fit, np.eye(4))

    def test_pipeline_and_cache_separate_exact_only_from_geometric(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            folder = root / "meshes/custom"
            folder.mkdir(parents=True)
            for name, points, worn in (("ground", self.points, False), ("worn", self.target, True)):
                data = json.loads(nif_model(points, worn))
                data["geometries"][0]["mat_path"] = "shell.mat"
                (folder / (name + ".nif")).write_text(json.dumps(data))
            source = InstalledAssets(DataFiles([root]))
            try:
                helmets = [{"form": "test.esm|000801", "ground": "custom/ground.nif",
                            "wornMale": "custom/worn.nif", "wornFemale": None}]
                args = (helmets, source, Converter(), root / "cache", {"test": 1}, np.eye(4))
                exact, _, _ = fit_models(*args, exact_only=True)
                self.assertTrue(exact[0]["disabled"])
                fits, _, hits = fit_models(*args)
                self.assertEqual(hits, 0)
                self.assertEqual(fits[0]["method"], "geometric")
                self.assertEqual(fit_models(*args)[2], 1)
                self.assertTrue(fit_models(*args, exact_only=True)[0][0]["disabled"])
            finally:
                source.close()


if __name__ == "__main__":
    unittest.main()
