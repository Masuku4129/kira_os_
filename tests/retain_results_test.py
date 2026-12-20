#!/usr/bin/env python3
"""Functional tests for the QEMU/host case runner; no third-party tools."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

RUNNER = Path(__file__).resolve().parents[1] / "ci" / "retain_results.py"


def python_case(name, program, timeout=10):
    return {"name": name, "argv": [sys.executable, "-c", program], "timeout_sec": timeout}


class RetainResultsTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.out = self.root / "out"

    def run_cases(self, cases, jobs=2):
        spec = self.root / "spec.json"
        spec.write_text(json.dumps({"cases": cases}), encoding="utf-8")
        return subprocess.run(
            [sys.executable, str(RUNNER), "--spec", str(spec), "--out", str(self.out),
             "--jobs", str(jobs)],
            capture_output=True, text=True, timeout=30, check=False,
        )

    def result(self):
        return json.loads((self.out / "summary.json").read_text(encoding="utf-8"))

    def test_records_success_and_raw_channels(self):
        proc = self.run_cases([
            python_case("case-a", "import sys; print('regular output'); print('diagnostic', file=sys.stderr)"),
            python_case("case-b", "print('second result')"),
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        outcome = self.result()
        self.assertEqual((outcome["total"], outcome["failed"]), (2, 0))
        self.assertEqual([row["name"] for row in outcome["cases"]], ["case-a", "case-b"])
        a, b = outcome["cases"]
        self.assertEqual((a["status"], b["status"], a["exit_code"]), ("passed", "passed", 0))
        self.assertGreaterEqual(a["duration_sec"], 0)
        self.assertEqual((self.out / a["stdout"]).read_text(), "regular output\n")
        self.assertEqual((self.out / a["stderr"]).read_text(), "diagnostic\n")
        combined = (self.out / a["log"]).read_text()
        self.assertIn("regular output", combined)
        self.assertIn("diagnostic", combined)

    def test_records_independent_results_after_runtime_and_start_failures(self):
        proc = self.run_cases([
            python_case("normal-failure", "import sys; print('failed check', file=sys.stderr); sys.exit(7)"),
            {"name": "missing-tool", "argv": [str(self.root / "not-installed")], "timeout_sec": 10},
            python_case("slow-case", "import time; print('started', flush=True); time.sleep(10)", 0.3),
            python_case("independent", "print('still ran')"),
        ], jobs=1)
        self.assertEqual(proc.returncode, 1, proc.stderr)
        outcome = self.result()
        self.assertEqual((outcome["total"], outcome["failed"]), (4, 3))
        normal, missing, slow, independent = outcome["cases"]
        self.assertEqual((normal["status"], normal["exit_code"]), ("failed", 7))
        self.assertEqual((missing["status"], missing["exit_code"]), ("start_error", None))
        self.assertEqual(slow["status"], "timeout")
        self.assertEqual(independent["status"], "passed")
        self.assertIn("failed check", (self.out / normal["log"]).read_text())
        self.assertIn("[normal-failure stderr] failed check", proc.stdout)
        self.assertLess(proc.stdout.index("FAILED normal-failure"),
                        proc.stdout.index("PASSED independent"))
        self.assertTrue(missing["error"])
        self.assertIn("started", (self.out / slow["log"]).read_text())
        self.assertIn("still ran", (self.out / independent["log"]).read_text())

    def test_checks_entire_spec_before_starting(self):
        marker = self.root / "case-ran"
        proc = self.run_cases([
            python_case("same-name", f"from pathlib import Path; Path({str(marker)!r}).touch()"),
            python_case("same-name", "print('duplicate')"),
        ])
        self.assertEqual(proc.returncode, 2, proc.stderr)
        self.assertFalse(marker.exists())
        self.assertIn("duplicate", proc.stderr)

    def test_timeout_stops_a_child_in_the_same_group(self):
        ready = self.root / "child-started"
        finished = self.root / "child-finished"
        child = (
            f"from pathlib import Path; import time; Path({str(ready)!r}).touch(); "
            f"time.sleep(0.9); Path({str(finished)!r}).touch()"
        )
        parent = (
            f"import subprocess,sys,time; subprocess.Popen([sys.executable, '-c', {child!r}]); "
            "time.sleep(10)"
        )
        proc = self.run_cases([python_case("timer", parent, 0.5)])
        self.assertEqual(proc.returncode, 1, proc.stderr)
        self.assertEqual(self.result()["cases"][0]["status"], "timeout")
        self.assertTrue(ready.exists())
        import time
        time.sleep(1.0)
        self.assertFalse(finished.exists())


if __name__ == "__main__":
    unittest.main()
