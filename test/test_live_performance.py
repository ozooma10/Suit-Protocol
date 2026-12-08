import importlib.util
import json
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("suit_perf", ROOT / "tools/Summarize-Performance.py")
perf = importlib.util.module_from_spec(spec)
spec.loader.exec_module(perf)
LIMITS = json.loads((ROOT / "test/performance-budgets.json").read_text())["live"]


def example_report():
    phases = ("drainCommands", "proxyMaintenance", "availabilityCheck", "policyObservation", "protocolTick",
              "hairMaintenance", "environment", "companionTick", "sceneStart", "sceneEvent", "firstPersonFade")
    text = "\n".join(["frames 100, mod time total 10.000 ms, avg 0.1000 ms, spikes(>=4.000 ms) 0",
                      "worst frame: total 1.000 ms", "tick distribution: p50<=0.10 ms, p95<=0.25 ms, p99<=1.00 ms",
                      *(f"zone {zone}: calls 100, total 10.000 ms, avg 0.1000 ms, max 1.000 ms" for zone in phases)])
    windows = []
    for name in ("exterior-idle", "exterior-companion", "cold-arrival", "interior-stowed", "warm-cycle-1",
                 "first-person-cycle", "cydonia-arrival", "cydonia-idle"):
        scene_pairs = []
        if name == "cold-arrival":
            scene_pairs = [(actor, "suitprotocol.route.helmet.head_to_stowed") for actor in ("00000014", "00005986")]
        if name in {"warm-cycle-1", "first-person-cycle"}:
            player = ("suitprotocol.route.helmet.stowed_to_head.heller", "suitprotocol.route.helmet.head_to_held") if name == "warm-cycle-1" else (
                "suitprotocol.helmet_1p_equip", "suitprotocol.helmet_1p_remove")
            scene_pairs = [("00000014", player[0]), ("00005986", "suitprotocol.route.helmet.stowed_to_head"),
                           ("00000014", player[1]), ("00005986", "suitprotocol.route.helmet.head_to_stowed")]
        scenes = [dict(handle=hex(i + 1), actor=actor, route=route) for i, (actor, route) in enumerate(scene_pairs)]
        windows.append(dict(name=name, perf=text, sceneEvidence=scenes, sceneStarts=len(scenes), processCpuMs=0, elapsedMs=1))
    return dict(label="fixture", cycles=1, firstPerson=True, outcome="passed-measurement", windows=windows)


class LivePerformanceTests(unittest.TestCase):
    def failures(self, report):
        return perf.check_budgets(report, perf.summarize(Path("fixture.json"), report), LIMITS)

    def test_nested_timings_are_independent(self):
        self.assertEqual(self.failures(example_report()), [])

    def test_expensive_callback_between_ticks_fails_separately(self):
        report = example_report()
        text = report["windows"][0]["perf"]
        report["windows"][0]["perf"] = text.replace(
            "zone sceneEvent: calls 100, total 10.000 ms, avg 0.1000 ms, max 1.000 ms",
            "zone sceneEvent: calls 100, total 10.000 ms, avg 0.1000 ms, max 5.000 ms")
        self.assertTrue(any("sceneEvent max" in issue for issue in self.failures(report)))

    def test_startup_requires_one_time_zone_and_enforces_its_own_limit(self):
        report = example_report()
        window = report["windows"][0]
        def check():
            row = perf.summarize(Path("fixture.json"), report)[0]
            return perf.check_window(row, window["perf"], LIMITS, "transition", ["initializeRuntime"])
        self.assertTrue(any("missing timing zones initializeRuntime" in issue for issue in check()))
        window["perf"] += "\nzone initializeRuntime: calls 1, total 26.000 ms, avg 26.000 ms, max 26.000 ms"
        self.assertTrue(any("initializeRuntime max" in issue for issue in check()))
        window["perf"] = window["perf"].replace("26.000", "1.000")
        self.assertEqual(check(), [])

    def test_missing_duplicate_and_insufficient_windows(self):
        report = example_report()
        report["cycles"] = 2
        report["windows"][-1]["name"] = "interior-stowed"
        report["windows"][0]["perf"] = report["windows"][0]["perf"].replace("frames 100", "frames 1")
        failures = self.failures(report)
        for fragment in ("missing window warm-cycle-2", "duplicate window", "missing window cydonia-idle", "1 frames"):
            self.assertTrue(any(fragment in failure for failure in failures), failures)

    def test_missing_metric_zone_and_independent_budget_failures(self):
        report = example_report()
        window = report["windows"][0]
        window["perf"] = window["perf"].replace("worst frame:", "missing:").replace("zone environment:", "missing:")
        window["perf"] = window["perf"].replace("avg 0.1000", "avg 2.1000").replace("p99<=1.00", "p99<=4.00")
        failures = self.failures(report)
        for fragment in ("worst_ms", "environment", "mean_ms", "p99_ms"):
            self.assertTrue(any(fragment in failure for failure in failures), failures)

    def test_rejects_wrong_actor_route_and_idle_motion(self):
        report = example_report()
        windows = report["windows"]
        windows[0]["sceneEvidence"] = windows[2]["sceneEvidence"]
        windows[2]["sceneEvidence"][1]["actor"] = "00000014"
        windows[4]["sceneEvidence"][0]["route"] = "suitprotocol.helmet_1p_equip"
        windows[5]["sceneEvidence"][2]["handle"] = "0x00000000"
        windows[6]["sceneEvidence"] = windows[2]["sceneEvidence"]
        failures = self.failures(report)
        for fragment in ("exterior-idle", "cold-arrival", "warm-cycle-1", "first-person-cycle", "cydonia-arrival"):
            self.assertTrue(any(fragment in failure for failure in failures), failures)

    def test_historical_report_remains_summarizable(self):
        report = example_report()
        for window in report["windows"]:
            window.pop("sceneEvidence")
            window["perf"] = window["perf"].split("tick distribution:")[0]
        rows = perf.summarize(Path("legacy.json"), report)
        self.assertIsNone(rows[0]["p99_ms"])
        self.assertTrue(perf.check_budgets(report, rows, LIMITS))
