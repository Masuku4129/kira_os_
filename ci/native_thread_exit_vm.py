#!/usr/bin/env python3
"""C2 native thread exit: build on KIRA and run without capabilities in QEMU.

Pass a fresh built disk and the matching x86 ISO or ARM64 kernel. Run one
invocation per architecture, each with a separate new output directory.
This does not test foreign ABIs (C3) or whole-guest virtualization (C4).
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess

from memory_vm import Guest, PROMPT

FIXTURE = Path(__file__).resolve().parents[1] / "tests/kcc/native/threadexit.c"
USER = re.compile(rb"\[USER pid ([1-9]\d*)\] native-thread-exit: pid=([1-9]\d*)\r?\n")
EXIT = re.compile(rb"\[KIRA PROC\] pid ([1-9]\d*) 'local-threxit' finished, "
                  rb"exit code (\d+), address space destroyed \((\d+) pages returned to PMM\)\.\r?\n")
COMPILED = rb"kcc: ok: threxit\.c -> threxit, [1-9]\d* "
LOCAL = (r"\[LOCAL\] /data/kcc/threxit запускается по явной команде пользователя "
         r"как 'local-threxit' без прав").encode()


def evidence(serial):
    user, exits = list(USER.finditer(serial)), list(EXIT.finditer(serial))
    if len(user) != 1 or len(exits) != 1 or user[0].end() > exits[0].start():
        raise RuntimeError("expected one native PID row before one kernel cleanup row")
    writer, self_pid = map(int, user[0].groups())
    pid, code, pages = map(int, exits[0].groups())
    if not (writer == self_pid == pid and code == 7 and pages > 0):
        raise RuntimeError(f"native exit mismatch: writer={writer} self={self_pid} "
                           f"cleanup={pid} status={code} pages={pages}")
    return {"pid": pid, "exit_code": code, "pmm_pages_returned": pages}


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
            subprocess.run([a.kfstool, str(disk), "put", "/data/kcc/threxit.c", str(FIXTURE)],
                           stdout=kfs, stderr=subprocess.STDOUT, check=True, timeout=30)
        if subprocess.check_output([a.kfstool, str(disk), "cat", "/data/kcc/threxit.c"],
                                   timeout=30) != FIXTURE.read_bytes():
            raise RuntimeError("guest disk did not preserve the exact source fixture")
        with (a.out / "serial.log").open("wb") as serial, (a.out / "qemu.log").open("wb") as qlog:
            with subprocess.Popen(boot + common, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=qlog) as process:
                try:
                    g = Guest(process, serial)
                    g.expect(rb"\[KIRA FS\] KiraFS mounted", 0, 90)
                    g.expect(re.escape(PROMPT), 0)
                    g.command("ai observe")
                    start = g.command("cc threxit.c threxit")
                    g.expect(COMPILED, start, 60)
                    start = g.command("runlocal threxit")
                    g.expect(LOCAL, start)
                    g.expect(USER, start, 30)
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
    print(f"{a.arch}: " + (f"native thread exit PASS (PID {result['pid']}, status 7, "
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
