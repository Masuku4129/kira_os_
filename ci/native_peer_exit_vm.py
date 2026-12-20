#!/usr/bin/env python3
"""Observe ordinary non-last native thread exit through the trusted mt program and ps."""
import argparse
import hashlib
import time
import json
from pathlib import Path
import re
import shutil
import subprocess

from memory_vm import Guest, PROMPT

USER = re.compile(rb"\[USER pid ([1-9]\d*)\] native-peer: worker ready\r?\n")
WORKER = re.compile(rb"\[USER pid ([1-9]\d*)\] native-peer: worker exits 11\r?\n")
MAIN = re.compile(rb"\[USER pid ([1-9]\d*)\] native-peer: main reads 42 and exits 7\r?\n")
EXIT = re.compile(rb"\[KIRA PROC\] pid ([1-9]\d*) 'mt' finished, "
                  rb"exit code (\d+), address space destroyed \((\d+) pages returned to PMM\)\.\r?\n")


# ps shows one scheduler row per thread, not one process row with a count.
TABLE = re.compile(rb"(?m)^[ \t]+ID[ \t]+PID[ \t]+NAME[ \t]+STATE[^\r\n]*\r?\n"
                   rb"(.*?)^[ \t]+quantum:[^\r\n]*\r?$", re.S | re.M)
ROW = re.compile(rb"(?m)^[ \t]+([1-9]\d*)[ \t]+([1-9]\d*)[ \t]+mt[ \t]+"
                 rb"(?:ready|RUNNING|sleep|blocked)[ \t]+")


def live_snapshots(serial, pid):
    for table in TABLE.finditer(serial):
        tids = [int(row[1]) for row in ROW.finditer(table[1]) if int(row[2]) == pid]
        if len(tids) == len(set(tids)):
            yield frozenset(tids)


def observe_threads(g, pid, count):
    for _ in range(10):
        start = g.command("ps")
        if any(len(tids) == count for tids in live_snapshots(g.data[start:], pid)):
            return
        time.sleep(0.12)
    raise RuntimeError(f"ps did not show PID {pid} with {count} live threads")


def evidence(serial):
    records = [list(rx.finditer(serial)) for rx in (USER, WORKER, MAIN, EXIT)]
    if any(len(r) != 1 for r in records):
        raise RuntimeError("expected exactly one worker-ready, worker-exit, main and cleanup row")
    ready, worker, main, cleanup = (r[0] for r in records)
    if not ready.start() < worker.start() < main.start() < cleanup.start():
        raise RuntimeError("unexpected lifecycle order")
    pid = int(ready[1])
    final_pid, code, pages = map(int, cleanup.groups())
    if not int(worker[1]) == int(main[1]) == final_pid == pid or code != 7 or pages <= 0:
        raise RuntimeError("native peer cleanup identity, status or pages mismatch")
    before = [tids for tids in live_snapshots(serial[ready.end():worker.start()], pid) if len(tids) == 2]
    after = [tids for tids in live_snapshots(serial[worker.end():main.start()], pid) if len(tids) == 1]
    matches = [(two, one) for two in before for one in after if one < two]
    if not matches:
        raise RuntimeError("no matching two-thread and surviving single-thread ps snapshots")
    two, one = matches[0]
    return {"pid": pid, "exit_code": code, "pmm_pages_returned": pages,
            "initial_tids": sorted(two), "surviving_tid": next(iter(one)),
            "observed_live_threads": [2, 1], "shared_value": 42}


def run(a):
    a.out.mkdir(parents=True, exist_ok=False)
    disk = a.out / "work.disk"
    common = ["-m", "1G", "-smp", "2", "-display", "none", "-monitor", "none",
              "-serial", "stdio", "-nic", "none", "-drive", f"file={disk},id=data,format=raw,if=none",
              "-device", "virtio-blk-pci,drive=data,disable-legacy=on"]
    if a.arch == "x86":
        boot = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-vga", "std",
                "-boot", "order=d", "-cdrom", str(a.image)]
    else:
        boot = ["qemu-system-aarch64", "-machine", "virt,gic-version=3,accel=tcg",
                "-cpu", "cortex-a72", "-kernel", str(a.image)]
    if a.firmware:
        boot.extend(("-L", a.firmware))
    result = {"arch": a.arch, "ok": False}
    try:
        shutil.copyfile(a.disk, disk)
        with (a.out / "kfstool.log").open("wb") as kfs:
            elf = subprocess.check_output([a.kfstool, str(disk), "cat", "/bin/mt"],
                                          stderr=kfs, timeout=30)
        if not elf.startswith(b"\x7fELF"):
            raise RuntimeError("installed trusted /bin/mt is not an ELF")
        result["elf_sha256"] = hashlib.sha256(elf).hexdigest()
        with (a.out / "serial.log").open("wb") as serial, (a.out / "qemu.log").open("wb") as qlog:
            with subprocess.Popen(boot + common, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=qlog) as process:
                try:
                    g = Guest(process, serial)
                    g.expect(rb"\[KIRA FS\] KiraFS mounted", 0, 90)
                    g.expect(re.escape(PROMPT), 0)
                    g.command("ai observe")
                    start = g.command("run mt peer-exit")
                    ready = g.expect(USER, start, 30)
                    pid = int(ready[1])
                    observe_threads(g, pid, 2)
                    g.expect(WORKER, start, 30)
                    observe_threads(g, pid, 1)
                    g.expect(MAIN, start, 30)
                    g.expect(EXIT, start, 30)
                    g.command("status")
                    result.update(evidence(g.data[start:]))
                    result["ok"] = True
                finally:
                    if process.poll() is None:
                        process.terminate()
                        try:
                            process.wait(10)
                        except subprocess.TimeoutExpired:
                            process.kill()
                            process.wait(10)
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        result["error"] = str(error)
    finally:
        disk.unlink(missing_ok=True)
        (a.out / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"{a.arch}: " + (f"native non-last thread exit PASS (PID {result['pid']}, status 7, "
                           f"{result['pmm_pages_returned']} PMM pages)" if result["ok"]
                           else result.get("error", "failed")))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--arch", choices=("x86", "arm64"), required=True)
    p.add_argument("--image", type=Path, required=True)
    p.add_argument("--disk", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--kfstool", default="tools/kfstool")
    p.add_argument("--firmware")
    raise SystemExit(run(p.parse_args()))
