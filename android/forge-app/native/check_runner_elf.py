#!/usr/bin/env python3
"""Verify Android AArch64 PIE loader and every PT_LOAD's 16 KiB alignment."""
import re
import sys


def check(report):
    if (not re.search(r"^\s*Type:\s+DYN\b", report, re.MULTILINE)
            or not re.search(r"^\s*Machine:\s+AArch64\b", report, re.MULTILINE)
            or "[Requesting program interpreter: /system/bin/linker64]" not in report):
        raise SystemExit("expected AArch64 Bionic PIE")
    loads = 0
    for line in report.splitlines():
        columns = line.split()
        if not columns or columns[0] != "LOAD":
            continue
        loads += 1
        if len(columns) < 8:
            raise SystemExit(f"unreadable PT_LOAD: {line}")
        offset, address, alignment = [int(columns[i], 16) for i in (1, 2, -1)]
        if (alignment < 0x4000 or alignment & (alignment - 1)
                or offset % alignment != address % alignment):
            raise SystemExit(f"PT_LOAD not congruent and aligned for 16 KiB: {line}")
    if not loads:
        raise SystemExit("no PT_LOAD segments")
    print(f"AArch64 Bionic PIE: {loads} PT_LOAD segments satisfy 16 KiB alignment")


if __name__ == "__main__":
    check(sys.stdin.read())
