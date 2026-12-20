#!/usr/bin/env python3
"""Functional tests for the QEMU/host case runner; no third-party tools."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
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

    def platform_case(self, script, timeout=10):
        (self.root / "ci").mkdir()
        (self.root / "ci" / "arm64_vm.py").write_text(script)
        return {"name": "arm64-platform", "argv": ["python3", "ci/arm64_vm.py"],
                "timeout_sec": timeout}

    def test_platform_failure_visible_before_later_serial_work(self):
        raw = ("unrelated output\n" + "x" * 300 + "KIRA_ARM64_RESULT OK arm64-fake 0.1\n"
               "KIRA_ARM64_RESULT FAIL arm64-fake 0.1 extra\n")
        case = self.platform_case(
            "import os, sys, time\n"
            "from pathlib import Path\n"
            f"print({raw!r}, end='', flush=True)\n"
            "if os.environ.get('KIRA_COLLECT_ARM64_PROGRESS') == '1':\n"
            "    print('KIRA_ARM64_RESULT FAIL arm64-gic', end='', flush=True)\n"
            "    time.sleep(0.35)\n"
            "    print('v3 0.1', flush=True)\n"
            "print('scenario detail', file=sys.stderr, flush=True)\n"
            "while not Path('continue').exists(): time.sleep(0.02)\n"
            "print('KIRA_ARM64_RESULT OK arm64-gicv2 0.2', flush=True)\n"
            "print('second result', flush=True)\n"
            "sys.exit(1)\n"
        )
        spec = self.root / "spec.json"
        spec.write_text(json.dumps({"cases": [case, python_case("other", "print('also ran')")]}))
        live = self.root / "live"
        with live.open("wb") as stream, subprocess.Popen(
                [sys.executable, str(RUNNER), "--spec", str(spec), "--out", str(self.out),
                 "--jobs", "2"], cwd=self.root, stdout=stream, stderr=stream) as runner:
            try:
                deadline = time.monotonic() + 4
                while "SUBFAIL arm64-platform/arm64-gicv3" not in live.read_text():
                    self.assertLess(time.monotonic(), deadline, live.read_text())
                    self.assertIsNone(runner.poll(), live.read_text())
                    time.sleep(0.02)
                self.assertIsNone(runner.poll())
            finally:
                (self.root / "continue").touch()
                self.assertEqual(runner.wait(timeout=15), 1)
        events = live.read_text()
        self.assertIn("SUBPASS arm64-platform/arm64-gicv2", events)
        self.assertNotIn("SUBPASS arm64-platform/arm64-fake", events)
        self.assertNotIn("SUBFAIL arm64-platform/arm64-fake", events)
        a, b = self.result()["cases"]
        self.assertEqual((a["status"], b["status"], a["exit_code"]), ("failed", "passed", 1))
        self.assertEqual((self.out / a["stdout"]).read_text(),
                         raw + "KIRA_ARM64_RESULT FAIL arm64-gicv3 0.1\n"
                         "KIRA_ARM64_RESULT OK arm64-gicv2 0.2\nsecond result\n")
        self.assertEqual((self.out / a["stderr"]).read_text(), "scenario detail\n")
        self.assertIn("second result", (self.out / a["log"]).read_text())

    def test_platform_name_alone_does_not_enable_progress(self):
        proc = self.run_cases([
            python_case("arm64-platform", "print('KIRA_ARM64_RESULT FAIL arm64-gicv3 0.1')"),
        ])
        self.assertEqual(proc.returncode, 0)
        self.assertNotIn("SUBFAIL", proc.stdout)
        self.assertEqual(self.result()["cases"][0]["status"], "passed")

    def test_platform_timeout_preserves_partial_record_without_forwarding(self):
        case = self.platform_case(
            "import time; print('KIRA_ARM64_RESULT FAIL arm64-gicv3 0.1', "
            "end='', flush=True); time.sleep(10)", timeout=0.5)
        spec = self.root / "spec.json"
        spec.write_text(json.dumps({"cases": [case]}))
        proc = subprocess.run(
            [sys.executable, str(RUNNER), "--spec", str(spec), "--out", str(self.out)],
            cwd=self.root, capture_output=True, text=True, timeout=10, check=False)
        self.assertEqual(proc.returncode, 1)
        self.assertNotIn("SUBFAIL", proc.stdout)
        outcome = self.result()["cases"][0]
        self.assertEqual(outcome["status"], "timeout")
        self.assertEqual((self.out / outcome["stdout"]).read_text(),
                         "KIRA_ARM64_RESULT FAIL arm64-gicv3 0.1")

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
