"""A green QEMU shard must not silently omit requested scenarios."""
from contextlib import redirect_stdout, redirect_stderr
from io import StringIO
import json
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch
from ci import bsdwww, kira_vm


class VmSelectionTests(unittest.TestCase):
    def test_openbsd_recipe_preserves_diagnostic_in_skip_reason(self):
        fetch = SimpleNamespace(returncode=0)
        failed = SimpleNamespace(
            returncode=1,
            stderr="preparing recipe\nfxp_pci: license gate: driver sources have mixed licenses\n",
        )
        with tempfile.TemporaryDirectory() as out, redirect_stderr(StringIO()):
            with patch.object(bsdwww.subprocess, "run", side_effect=[fetch, failed]):
                with self.assertRaisesRegex(RuntimeError, r"exit 1.*fxp_pci: license gate"):
                    bsdwww.build(name="fxp_pci", out=out)

    def test_explicit_external_skip_and_typo_are_distinct(self):
        cases = [{"name": "boot"}, {"name": "external"}]
        selected, coverage = kira_vm.select_scenarios(
            cases, ["boot", "missing-bsd", "typo"], {"missing-bsd": "fixture fetch failed"}, False)
        self.assertEqual(selected, cases[:1])
        self.assertEqual(coverage["requested"], ["boot", "missing-bsd", "typo"])
        self.assertEqual(coverage["skipped"], {"missing-bsd": "fixture fetch failed"})
        self.assertEqual(coverage["unknown"], ["typo"])

    def test_available_case_is_run_even_when_named_as_optional(self):
        cases = [{"name": "boot"}, {"name": "drvget-bsd"}]
        selected, coverage = kira_vm.select_scenarios(
            cases, ["drvget-bsd"], {"drvget-bsd": "stale fixture status"}, False)
        self.assertEqual(selected, cases[1:])
        self.assertFalse(coverage["skipped"])
        self.assertFalse(coverage["unknown"])

    def test_full_selection_lists_skipped_external_cases(self):
        cases = [{"name": "boot"}]
        selected, coverage = kira_vm.select_scenarios(
            cases, [], {"drvget-bsd": "fixture unavailable"}, True)
        self.assertEqual(selected, cases)
        self.assertEqual(coverage["requested"], ["boot", "drvget-bsd"])
        self.assertIn("drvget-bsd", coverage["skipped"])

    def test_runner_writes_skip_and_rejects_unknown(self):
        scenario_fixture = SimpleNamespace(ALL=[{"name": "boot"}], UNAVAILABLE={"missing-bsd": "fixture fetch failed"})
        result = {"name": "boot", "ok": True, "seconds": 1}
        with tempfile.TemporaryDirectory() as out, patch.dict("sys.modules", {"scenarios": scenario_fixture}):
            argv = ["kira_vm", "--out", out, "--scenario", "boot", "--scenario", "missing-bsd", "--scenario", "typo"]
            err = StringIO()
            with (patch("sys.argv", argv), patch.object(kira_vm, "run", return_value=result) as run,
                  redirect_stdout(StringIO()), redirect_stderr(err)):
                self.assertEqual(kira_vm.main(), 1)
                self.assertEqual(run.call_count, 1)
            self.assertIn("SKIP missing-bsd: fixture fetch failed", err.getvalue())
            self.assertIn("FAIL unknown QEMU scenario: typo", err.getvalue())
            coverage = json.loads((Path(out) / "qemu-coverage.json").read_text())
            self.assertEqual(coverage["skipped"], {"missing-bsd": "fixture fetch failed"})
            self.assertEqual(coverage["unknown"], ["typo"])
            self.assertEqual(json.loads((Path(out) / "summary.json").read_text()), [result])
