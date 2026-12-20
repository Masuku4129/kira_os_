#!/usr/bin/env python3
"""Observe ordinary non-last native thread exit through runlocal and ps."""
import argparse
import hashlib
import time
import json
from pathlib import Path
import re
import shutil
import subprocess

from memory_vm import Guest, PROMPT

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests/kcc/native/threadpeer.c"
USER = re.compile(rb"\[USER pid ([1-9]\d*)\] native-peer: worker ready\r?\n")
WORKER = re.compile(rb"\[USER pid ([1-9]\d*)\] native-peer: worker exits 11\r?\n")
MAIN = re.compile(rb"\[USER pid ([1-9]\d*)\] native-peer: main reads 42 and exits 7\r?\n")
EXIT = re.compile(rb"\[KIRA PROC\] pid ([1-9]\d*) 'local-thrpeer' finished, "
                  rb"exit code (\d+), address space destroyed \((\d+) pages returned to PMM\)\.\r?\n")
LOCAL = (r"\[LOCAL\] /data/kcc/thrpeer запускается по явной команде пользователя "
         r"как 'local-thrpeer' без прав").encode()


def thread_row(pid, count):
    return re.compile(rb"(?m)^[ \t]+" + str(pid).encode() + rb"[ \t]+local-thrpeer[ \t]+"
                     + str(count).encode() + rb"\r?$")


def observe_threads(g, pid, count):
    row = thread_row(pid, count)
    for _ in range(10):
        start = g.command("ps")
        if row.search(g.data[start:]):
            return
        time.sleep(0.12)
    raise RuntimeError(f"ps did not show PID {pid} with {count} threads")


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
    if not thread_row(pid, 2).search(serial[ready.end():worker.start()]):
        raise RuntimeError("no two-thread observation before worker exit")
    if not thread_row(pid, 1).search(serial[worker.end():main.start()]):
        raise RuntimeError("no surviving single-thread observation before main exit")
    return {"pid": pid, "exit_code": code, "pmm_pages_returned": pages,
            "observed_live_threads": [2, 1], "shared_value": 42}


def compile_fixture(a):
    target = "x86_64" if a.arch == "x86" else "aarch64"
    linker = "user.ld" if a.arch == "x86" else "user_arm64.ld"
    x86 = ["-mno-red-zone", "-mno-sse", "-mno-mmx"] if a.arch == "x86" else []
    obj, elf = a.out / "threadpeer.o", a.out / "thrpeer.elf"
    with (a.out / "compiler.log").open("wb") as log:
        subprocess.run(["clang", "--target=" + target + "-unknown-none-elf", "-ffreestanding",
                        "-fno-builtin", "-fPIE", "-fvisibility=hidden", "-fno-stack-protector",
                        "-fno-asynchronous-unwind-tables", "-O2", "-Wall", "-Wextra", "-Werror",
                        *x86, "-I", str(ROOT / "userland"), "-c", str(FIXTURE), "-o", str(obj)],
                       stdout=log, stderr=subprocess.STDOUT, check=True, timeout=30)
        subprocess.run(["ld.lld", "-T", str(ROOT / "userland" / linker), "-z", "max-page-size=4096",
                        "-z", "noseparate-code", "-z", "norelro", "-o", str(elf), str(obj)],
                       stdout=log, stderr=subprocess.STDOUT, check=True, timeout=30)
    return elf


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
        elf = compile_fixture(a)
        result["elf_sha256"] = hashlib.sha256(elf.read_bytes()).hexdigest()
        shutil.copyfile(a.disk, disk)
        with (a.out / "kfstool.log").open("wb") as kfs:
            subprocess.run([a.kfstool, str(disk), "put", "/data/kcc/thrpeer", str(elf)],
                           stdout=kfs, stderr=subprocess.STDOUT, check=True, timeout=30)
        if subprocess.check_output([a.kfstool, str(disk), "cat", "/data/kcc/thrpeer"],
                                   timeout=30) != elf.read_bytes():
            raise RuntimeError("guest disk did not preserve the exact ELF fixture")
        with (a.out / "serial.log").open("wb") as serial, (a.out / "qemu.log").open("wb") as qlog:
            with subprocess.Popen(boot + common, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=qlog) as process:
                try:
                    g = Guest(process, serial)
                    g.expect(rb"\[KIRA FS\] KiraFS mounted", 0, 90)
                    g.expect(re.escape(PROMPT), 0)
                    g.command("ai observe")
                    start = g.command("runlocal thrpeer")
                    g.expect(LOCAL, start)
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
