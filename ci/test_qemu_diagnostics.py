"""Regression cases for bounded QEMU log summaries."""
from pathlib import Path
import json
import tempfile
import unittest

from ci.kira_vm import VM
from ci.qemu_diagnostics import summarize_qemu_log


class QemuDiagnosticsTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.log = Path(tmp.name) / "qemu.log"

    def test_detects_markers_split_across_reads_without_double_count(self):
        before = b"Invalid read at addr x\nInvalid write at addr y\n"
        after = b"Invalid read at addr z\nInvalid read at addr q\n"
        self.log.write_bytes(before + after)
        for block in (1, 2, 9, len(before) + 10):
            with self.subTest(block=block):
                report = summarize_qemu_log(self.log, len(before), block)
                self.assertEqual(report["before_marker"], {"invalid_reads": 1, "invalid_writes": 1})
                self.assertEqual(report["after_marker"], {"invalid_reads": 2, "invalid_writes": 0})

    def test_missing_or_unobserved_boundary_is_not_a_zero_guest_count(self):
        self.assertEqual(summarize_qemu_log(self.log, None)["boundary"], "log-missing")
        self.log.write_bytes(b"Invalid write at addr z")
        for marker in (None, -1, 999):
            report = summarize_qemu_log(self.log, marker)
            self.assertIsNone(report["before_marker"])
            self.assertIsNone(report["after_marker"])
            self.assertEqual(report["total"]["invalid_writes"], 1)

    def test_marker_cutting_a_diagnostic_preserves_total(self):
        self.log.write_bytes(b"xx Invalid read at addr y")
        report = summarize_qemu_log(self.log, 9, 3)
        self.assertEqual(report["total"]["invalid_reads"], 1)
        self.assertEqual(report["crossing_marker"]["invalid_reads"], 1)

    def test_valid_zero_boundary_counts_everything_after(self):
        self.log.write_bytes(b"Invalid read at addr y")
        report = summarize_qemu_log(self.log, 0)
        self.assertEqual(report["before_marker"]["invalid_reads"], 0)
        self.assertEqual(report["after_marker"]["invalid_reads"], 1)

    def test_scenario_reuse_and_two_phases_keep_separate_reports(self):
        out = self.log.parent / "scenario"
        out.mkdir()
        (out / "qemu.log").write_bytes(b"old scenario")
        (out / "qemu-phase-09.log").write_bytes(b"old phase")
        (out / "keep.log").write_bytes(b"not a diagnostics log")
        disk = self.log.parent / "base.disk"
        disk.write_bytes(b"disk")
        vm = VM({}, str(out), "kira.iso", str(disk), False, 1)
        self.assertFalse((out / "qemu.log").exists())
        self.assertFalse((out / "qemu-phase-09.log").exists())
        self.assertTrue((out / "keep.log").exists())
        for serial_offset, pattern in ((42, b"Invalid read at addr x"), (84, b"Invalid write at addr y")):
            vm.begin_qemu_log()
            path = Path(vm.qemu_logs[-1]["path"])
            path.write_bytes(pattern)
            vm.mark_guest_ready(serial_offset)
            with path.open("ab") as log:
                log.write(b"\nInvalid read at addr z")
        vm.write_qemu_diagnostics()
        logs = json.loads((out / "qemu-diagnostics.json").read_text())["logs"]
        self.assertEqual([x["path"] for x in logs], ["qemu.log", "qemu-phase-02.log"])
        self.assertEqual([x["serial_offset"] for x in logs], [42, 84])
        self.assertEqual([x["after_marker"]["invalid_reads"] for x in logs], [1, 1])
        self.assertEqual([x["before_marker"]["invalid_writes"] for x in logs], [0, 1])
