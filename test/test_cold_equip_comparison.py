import importlib.util
import json
from pathlib import Path
import tempfile
import unittest


script = Path(__file__).resolve().parents[1] / "tools/Compare-ColdHelmetEquip.py"
spec = importlib.util.spec_from_file_location("cold_equip_comparison", script)
comparison = importlib.util.module_from_spec(spec)
spec.loader.exec_module(comparison)


class ColdEquipComparisonTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.directory = Path(temporary.name)

    def report(self, variant, process, worst, callback, **overrides):
        within = max(worst, callback) < 4.0
        data = {
            "variant": variant, "outcome": "passed" if within or variant == "baseline" else "failed",
            "measurementComplete": True, "underBudget": within, "caseName": "helmet",
            "dllSha256": "A" * 64 if variant == "baseline" else "B" * 64,
            "processStartFileTime": str(process), "worstBudgetMs": 4, "equipToReadyMs": 42,
            "plugin": "example.esm", "localFormId": "001", "ground": "ground.nif", "worn": "worn.nif",
            "fitId": "runtime-exact", "seedSha256": "C" * 64, "profile": {"frames": 550, "p99_ms": 0.25,
                "worst_ms": worst, "spikes": int(worst >= 4), "zones": {"sceneEvent": {"calls": 8, "maximum_ms": callback}}},
        }
        data.update(overrides)
        path = self.directory / f"{variant}-{process}.json"
        path.write_text(json.dumps(data), encoding="utf-8")
        return path

    def test_exposes_baseline_overrun_and_compares_all_repetitions(self):
        before = [self.report("baseline", 1, 6.1, 0.5), self.report("baseline", 2, 4.2, 0.4)]
        after = [self.report("candidate", 3, 1.3, 0.4), self.report("candidate", 4, 2.4, 0.6)]
        result = comparison.compare(before, after)
        self.assertTrue(result["passed"])
        case = result["cases"]["helmet"]
        self.assertEqual(case["max_tick_reduction_ms"], 3.7)
        self.assertEqual(case["candidate"]["max_callback_ms"], 0.6)
        self.assertEqual(len(case["candidate"]["runs"]), 2)

    def test_complete_strict_budget_failure_remains_comparable(self):
        for tick, callback in [(4.0, 0.2), (1.1, 4.0)]:
            with self.subTest(tick=tick, callback=callback):
                before = self.report("baseline", 1, 5.0, 0.1)
                after = self.report("candidate", 2, tick, callback)
                self.assertFalse(comparison.compare([before], [after])["passed"])

    def test_rejects_same_process_or_different_fixture(self):
        before = self.report("baseline", 1, 6.0, 0.2)
        for process, change in [(1, {}), (2, {"seedSha256": "D" * 64}), (2, {"measurementComplete": False})]:
            with self.subTest(process=process, change=change):
                after = self.report("candidate", process, 2.0, 0.2, **change)
                with self.assertRaises(ValueError):
                    comparison.compare([before], [after])
        with self.assertRaisesRegex(ValueError, "repeated"):
            comparison.compare([before, before], [self.report("candidate", 2, 1.0, 0.2)])
        immediate = self.report("candidate", 3, 2.0, 0.2, immediateRequest=True,
                                requestBeforeReady=True, readyBeforeSceneStart=True)
        with self.assertRaisesRegex(ValueError, "cases differ"):
            comparison.compare([before], [immediate])

    def test_immediate_request_requires_evidence_of_fit_before_scene_start(self):
        before = self.report("baseline", 1, 6.0, 0.2, immediateRequest=True)
        premature = self.report("candidate", 3, 2.0, 0.2, immediateRequest=True,
                                requestBeforeReady=True, readyBeforeSceneStart=False)
        with self.assertRaisesRegex(ValueError, "waited for this fit"):
            comparison.compare([before], [premature])
