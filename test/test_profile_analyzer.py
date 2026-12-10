import importlib.util
import json
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("sp_analyze", ROOT / "tools/profiling/Analyze-Profile.py")
ANALYZE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(ANALYZE)


class ProfileAnalyzerTests(unittest.TestCase):
    def test_offline_findings_and_comparison(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            before_doc = {
                "schema": 2,
                "kind": "suit-protocol-offline-bench",
                "passed": True,
                "budgets": "test/performance-budgets.json",
                "workloads": [
                    {
                        "workload": "tether_live_lbs_anchor",
                        "category": "tether",
                        "tier": "per_frame_main",
                        "description": "LBS blend",
                        "operations_per_sample": 1000,
                        "samples": 21,
                        "min_us": 0.9,
                        "median_us": 1.0,
                        "mean_us": 1.0,
                        "p95_us": 1.2,
                        "p99_us": 1.3,
                        "max_us": 1.5,
                        "stddev_us": 0.1,
                        "allocs_per_op": 2.0,
                        "alloc_bytes_per_op": 128.0,
                        "budget_us": None,
                        "passed": True,
                    },
                    {
                        "workload": "policy_tick",
                        "category": "policy",
                        "tier": "per_frame_main",
                        "description": "Policy",
                        "operations_per_sample": 1000,
                        "samples": 21,
                        "median_us": 0.5,
                        "mean_us": 0.5,
                        "p95_us": 0.6,
                        "max_us": 0.7,
                        "allocs_per_op": 0.0,
                        "alloc_bytes_per_op": 0.0,
                        "budget_us": 1.0,
                        "passed": True,
                    },
                ],
            }
            after_doc = json.loads(json.dumps(before_doc))
            # Optimize tether_live_lbs_anchor: 50% faster + zero allocs; regress policy_tick by +50%
            after_doc["workloads"][0]["p95_us"] = 0.55
            after_doc["workloads"][0]["allocs_per_op"] = 0.0
            after_doc["workloads"][0]["alloc_bytes_per_op"] = 0.0
            after_doc["workloads"][1]["p95_us"] = 0.95

            before_path = t / "before.json"
            after_path = t / "after.json"
            html_path = t / "dashboard.html"
            before_path.write_text(json.dumps(before_doc), encoding="utf-8")
            after_path.write_text(json.dumps(after_doc), encoding="utf-8")

            before_norm = ANALYZE.load_normalized(before_path)
            before_findings = ANALYZE.build_findings(before_norm)
            self.assertTrue(any(f["tag"] == "HOT_PATH_ALLOC" and f["name"] == "tether_live_lbs_anchor" for f in before_findings))

            after_norm = ANALYZE.load_normalized(after_path)
            comp = ANALYZE.attach_comparison(after_norm, before_norm)
            self.assertEqual(comp["faster"], 1)
            self.assertEqual(comp["slower"], 1)

            after_findings = ANALYZE.build_findings(after_norm)
            self.assertTrue(any(f["tag"] == "REGRESSION" and f["name"] == "policy_tick" for f in after_findings))

            rc = ANALYZE.main([str(after_path), "--compare", str(before_path), "--html", str(html_path), "--fail-on-regression", "20"])
            self.assertEqual(rc, 1)
            self.assertTrue(html_path.is_file())
            html_text = html_path.read_text(encoding="utf-8")
            self.assertIn("tether_live_lbs_anchor", html_text)
            self.assertIn("Suit Protocol Performance Audit Dashboard", html_text)

    def test_live_profile_self_time_and_lock_findings(self):
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            live_doc = {
                "schema": 1,
                "kind": "suit-protocol-live-profile",
                "plugin": "Suit Protocol",
                "dllVersion": "0.2.0",
                "gameVersion": "1.16.244",
                "label": "cydonia",
                "mode": "trace",
                "capture": {"reason": "command", "startedAt": "2026-12-09T00:00:00Z", "durationMs": 5000.0},
                "frames": {
                    "count": 300,
                    "gaps": 1,
                    "gapMs": 420.0,
                    "frameMs": {"mean": 16.6, "p50": 16.6, "p95": 17.2, "p99": 18.0, "max": 22.0},
                    "modMsPerFrame": {"mean": 0.45, "p50": 0.40, "p95": 0.80, "p99": 1.10, "max": 2.5},
                    "modMainMsPerFrame": {"mean": 0.30, "p50": 0.28, "p95": 0.55, "p99": 0.80, "max": 2.1},
                    "modWorkerMsPerFrame": {"mean": 0.15, "p50": 0.12, "p95": 0.25, "p99": 0.30, "max": 0.4},
                },
                "threads": [
                    {"tid": 1, "osTid": 1000, "name": "Game Main", "isMain": True, "scopeCalls": 300, "selfMs": 90.0, "selfAllocs": 600}
                ],
                "scopes": [
                    {
                        "name": "Tick.CompanionProximity",
                        "category": "Tick",
                        "site": "RuntimeService.cpp:377",
                        "kind": "scope",
                        "count": 300,
                        "callsPerFrame": 1.0,
                        "totalNs": 30_000_000.0,
                        "selfTotalNs": 30_000_000.0,
                        "meanNs": 100_000.0,
                        "selfMeanNs": 100_000.0,
                        "minNs": 50_000.0,
                        "p50Ns": 95_000.0,
                        "p95Ns": 180_000.0,
                        "p99Ns": 220_000.0,
                        "maxNs": 300_000.0,
                        "allocs": 600,
                        "allocBytes": 38400,
                        "selfAllocs": 600,
                        "selfAllocBytes": 38400,
                        "allocsPerCall": 2.0,
                        "selfAllocsPerCall": 2.0,
                        "threads": ["Game Main"],
                    },
                    {
                        "name": "Lock.Protocol",
                        "category": "Lock",
                        "site": "RuntimeService.cpp:230",
                        "kind": "wait",
                        "count": 300,
                        "callsPerFrame": 1.0,
                        "totalNs": 2_500_000.0,
                        "selfTotalNs": 2_500_000.0,
                        "meanNs": 8_333.0,
                        "selfMeanNs": 8_333.0,
                        "minNs": 100.0,
                        "p50Ns": 500.0,
                        "p95Ns": 20_000.0,
                        "p99Ns": 120_000.0,
                        "maxNs": 600_000.0,
                        "allocs": 0,
                        "allocBytes": 0,
                        "selfAllocs": 0,
                        "selfAllocBytes": 0,
                        "allocsPerCall": 0.0,
                        "selfAllocsPerCall": 0.0,
                        "threads": ["Game Main"],
                    },
                ],
                "counters": [],
            }
            stats_path = t / "20261209-120000-cydonia.stats.json"
            stats_path.write_text(json.dumps(live_doc), encoding="utf-8")

            # Directory auto-resolution must pick the newest *.stats.json.
            norm = ANALYZE.load_normalized(t)
            self.assertEqual(norm["kind"], "suit-protocol-live-profile")
            findings = ANALYZE.build_findings(norm)
            tags = {f["tag"] for f in findings}
            self.assertIn("HOT_PATH_ALLOC", tags)
            self.assertIn("LOCK_WAIT", tags)


if __name__ == "__main__":
    unittest.main()
