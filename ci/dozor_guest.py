#!/usr/bin/env python3
"""Exercise the actual separate Dozor ELF on a disposable, offline ARM64 guest."""
import argparse
import re
import shutil
import subprocess
from pathlib import Path

from memory_vm import Guest, PROMPT

RESULT = rb"\[USER pid (\d+)\] dozor 1\.1\.0-source: memory=262144 bytes verified samples=20 sleep_ticks=2 p50_ticks=(\d+) p95_ticks=(\d+) tick_ms=10\r?\n"
EXIT = rb"\[KIRA PROC\] pid (\d+) 'local-dozor' finished, exit code (\d+), address space destroyed \(([1-9]\d*) pages returned to PMM\)"


def run(args):
    args.out.mkdir(parents=True, exist_ok=True)
    disk = args.out / "temporary.disk"
    shutil.copyfile(args.disk, disk)
    subprocess.run([str(args.kfstool), str(disk), "put", "/data/kcc/dozor", str(args.elf)], check=True)
    cmd = ["qemu-system-aarch64", "-machine", "virt,gic-version=3,accel=tcg", "-cpu", "cortex-a72",
           "-kernel", str(args.kernel), "-m", "256", "-smp", "2", "-display", "none",
           "-monitor", "none", "-serial", "stdio", "-nic", "none", "-drive",
           f"file={disk},id=data,format=raw,if=none", "-device", "virtio-blk-pci,drive=data,disable-legacy=on"]
    try:
        with (args.out / "serial.log").open("wb") as serial, (args.out / "qemu.log").open("wb") as log:
            with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log) as proc:
                try:
                    g = Guest(proc, serial)
                    g.expect(rb"\[KIRA FS\] KiraFS mounted", 0, 90)
                    g.expect(re.escape(PROMPT), 0)
                    seen = set()
                    for _ in range(3):
                        start = g.command("runlocal dozor")
                        match = g.expect(RESULT, start, 20)
                        pid, p50, p95 = map(int, match.groups())
                        ex_pid, status, pages = map(int, g.expect(EXIT, start + match.end(), 20).groups())
                        if pid != ex_pid or pid in seen or status != 0 or pages < 64 or not 1 <= p50 <= p95:
                            raise RuntimeError(f"Dozor result invalid: PID {pid}/{ex_pid}, code {status}, pages {pages}, quantiles {p50}/{p95}")
                        seen.add(pid)
                        print(f"Dozor pid={pid} p50={p50 * 10}ms p95={p95 * 10}ms pages={pages}", flush=True)
                finally:
                    proc.kill()
    finally:
        disk.unlink(missing_ok=True)


if __name__ == "__main__":
    cmd = argparse.ArgumentParser(description=__doc__)
    for key in ("kernel", "disk", "elf", "kfstool", "out"):
        cmd.add_argument("--" + key, type=lambda s: Path(s).resolve(), required=True)
    run(cmd.parse_args())
