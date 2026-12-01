"""Offline motion regression tests, independent of CALUMI and private assets."""
from pathlib import Path
import subprocess
import sys
import unittest

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "authoring"))
from af_motion import Keyframes, Skeleton, contact_errors, prepare_tracks, sample
from rigid_math import quaternion, rotation_error, transform


class MotionTests(unittest.TestCase):
    def test_sampling_matches_sparse_reference_at_boundaries_and_half_frames(self):
        for rotation, values in ((False, [[1, 2, 3], [4, 5, 6], [8, 9, 10]]),
                                 (True, [[1, 0, 0, 0], [-.8, -.6, 0, 0], [0, 1, 0, 0]])):
            raw = [dict(frame=f, value=v) for f, v in zip((2, 5, 11), values)]
            prepared = Keyframes(raw)
            for frame in np.arange(0, 14, .5):
                np.testing.assert_array_equal(sample(prepared, frame, rotation), sample(raw, frame, rotation))
        with self.assertRaises(ValueError):
            Keyframes([dict(frame=0, value=1), dict(frame=0, value=2)])

    def test_transform_preserves_wxyz_and_quantized_bind_behavior(self):
        # Independent af_retarget.qrot formula, including nearly-unit binds.
        for q in ([1, 0, 0, 0], [0, 1, 0, 0], [.71, .2, -.3, .61]):
            w, x, y, z = q
            expected = []
            for v in np.eye(3):
                tx, ty, tz = 2*(y*v[2]-z*v[1]), 2*(z*v[0]-x*v[2]), 2*(x*v[1]-y*v[0])
                expected.append([v[0]+w*tx+y*tz-z*ty, v[1]+w*ty+z*tx-x*tz, v[2]+w*tz+x*ty-y*tx])
            np.testing.assert_allclose(transform(q, [1, 2, 3])[:3, :3], np.array(expected).T, atol=1e-15)
        self.assertAlmostEqual(rotation_error(transform([0, 1, 0, 0], [0, 0, 0])), 180)
        np.testing.assert_allclose(quaternion(np.eye(4)), [1, 0, 0, 0])

    def test_fk_handles_parent_order_sparse_channels_and_subset(self):
        bones = [dict(name="child", parent=1), dict(name="root", parent=-1), dict(name="other", parent=1)]
        skeleton = Skeleton(bones, [transform([1, 0, 0, 0], t) for t in ([0, 2, 0], [1, 0, 0], [0, 0, 3])])
        tracks = prepare_tracks([dict(boneName="root", rotationSequence=[], scalarSequence=[],
                                     translationSequence=[dict(frame=0, value=[0, 0, 0]), dict(frame=2, value=[2, 0, 0])])])
        full, subset = skeleton.pose(tracks, 1), skeleton.pose(tracks, 1, names=["child"])
        np.testing.assert_allclose(full["child"][:3, 3], [2, 2, 0])
        self.assertEqual(set(subset), {"root", "child"})
        np.testing.assert_array_equal(full["child"], subset["child"])
        for bad in ([dict(name="cycle", parent=0)], [dict(name="missing", parent=2)]):
            with self.assertRaises(ValueError):
                Skeleton(bad, [np.eye(4)])

    def test_dense_guard_and_contact_window_remain_strict(self):
        skeleton = Skeleton([dict(name="C_Head", parent=-1), dict(name="R_AnimObject1", parent=0)], [np.eye(4)]*2)
        track = dict(boneName="R_AnimObject1", scalarSequence=[],
                     rotationSequence=[dict(frame=1, value=[1, 0, 0, 0])],
                     translationSequence=[dict(frame=1, value=[0, 0, .01])])
        with self.assertRaises(ValueError):
            skeleton.pose({track["boneName"]: track}, 0, dense=True)
        tracks = prepare_tracks([track])
        with self.assertRaises(ValueError):
            contact_errors(skeleton, tracks, [0], np.eye(4))
        errors = contact_errors(skeleton, tracks, [0], np.eye(4), required=lambda f: False)
        self.assertAlmostEqual(errors[0]["positionErrorM"], .01)

    def test_motion_clis_show_help_without_native_dependencies(self):
        for name in ("align_helmet_contact", "clip_native_animation", "prepare_mq101_preview",
                     "history/integrate_lin_equip", "history/prepare_lin_removal_preview",
                     "refine_helmet_clearance", "build_motion_variations", "build_variation_scenes",
                     "fit_helmet_hip", "build_removal_foley", "build_handling_foley",
                     "experiments/build_sound_comparison", "experiments/build_face_clearance_preview",
                     "experiments/encode_face_clearance_preview", "experiments/build_removal_audio"):
            result = subprocess.run([sys.executable, str(ROOT / "authoring" / (name + ".py")), "--help"],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == "__main__":
    unittest.main()
