"""Offline generation/inspection checks; no installed game assets required."""

import copy
import json
from pathlib import Path
import sys
import unittest

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "authoring"))
import build_helmet_model_fits as build
from inspect_helmet_fit import triangle_distances
from verify_helmet_model_fits import native_corrections


class HelmetModelFitTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = json.loads(build.SOURCE.read_text(encoding="utf-8"))
        cls.base = json.loads((ROOT / "dist/OSF/SuitProtocol/suitprotocol.osf.json").read_text(encoding="utf-8"))

    def test_generated_payload_is_current(self):
        for path, expected in build.generate(self.source).items():
            self.assertEqual(path.read_text(encoding="utf-8"), expected, str(path))

    def test_native_corrections_recover_each_measured_head_fit(self):
        corrections = native_corrections()
        self.assertEqual(len(corrections), len(self.source["fits"]))
        reference = np.array(self.source["referenceHeadFromGround"])
        for fit in self.source["fits"]:
            delta = corrections[fit["id"]]
            np.testing.assert_allclose(reference @ delta, fit["headFromGround"], atol=1e-7, rtol=0)
        self.assertEqual(sum(len(fit["forms"]) for fit in self.source["fits"]), 49)
        self.assertTrue(any("Spacesuit_Mark1_Helmet" in fit["forms"] for fit in self.source["excluded"]))
        self.assertFalse(any("Spacesuit_Mark1_Helmet" in fit["forms"] for fit in self.source["fits"]))

    def test_unverified_or_nonrigid_fit_cannot_be_generated(self):
        for field, value in (("method", "approximate"), ("maxResidualMm", .2), ("sex", "female")):
            bad = copy.deepcopy(self.source)
            bad["fits"][0][field] = value
            with self.assertRaises(ValueError):
                build.generate(bad)
        bad = copy.deepcopy(self.source)
        bad["fits"][0]["headFromGround"][0][0] = 2
        with self.assertRaises(ValueError):
            build.generate(bad)

    def test_every_prop_attachment_has_same_frame_appearance_cue(self):
        prop = self.base["props"]["helmet"]
        self.assertEqual(prop["node"], "R_AnimObject1")
        self.assertFalse(set(prop) & {"position", "rotation", "scale"})
        for scene in self.base["scenes"]:
            for stage in scene["stages"]:
                actions = [a for a in stage.get("action", []) if a["type"] == "osf.prop.attach"]
                for action in actions:
                    self.assertEqual(action["prop"], "helmet")
                    self.assertFalse(set(action) & {"source", "node", "attachmentNode", "position", "rotation", "scale", "use"})
                attachments = sorted(a["atFrame"] for a in actions)
                appearance = sorted(c["atFrame"] for c in stage.get("cue", []) if c["id"] == "suitprotocol.helmet.apply_appearance")
                self.assertEqual(attachments, appearance, scene["id"])

    def test_triangle_distance_covers_face_edge_vertex_and_degenerate(self):
        triangle = np.array([[[0., 0., 0.], [2., 0., 0.], [0., 2., 0.]]])
        points = np.array([[.5, .5, 1.], [1.5, 1.5, 0.], [3., 0., 0.], [0., 0., 0.]])
        np.testing.assert_allclose(triangle_distances(points, triangle), [1, np.sqrt(.5), 1, 0])
        np.testing.assert_allclose(triangle_distances(np.array([[0., 0., 2.]]), np.zeros((1, 3, 3))), [2])


if __name__ == "__main__":
    unittest.main()
