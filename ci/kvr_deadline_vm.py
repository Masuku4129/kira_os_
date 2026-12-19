#!/usr/bin/env python3
"""Verify the opt-in WASM execution budget without changing the shipped disk."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess

from memory_vm import EXIT, FIELDS, Guest, PROMPT

ROOT = Path(__file__).resolve().parents[1]
MODULE = "/wasm/kvrtimed.wasm"
SPAWN = rb"\[KIRA PROC\] pid (\d+) 'wasm' started from ELF:"
BEGIN = rb"kvr-deadline: begin"
DONE = rb"kvr-deadline: done"
STOP = rb"wasm: stopped: execution deadline exceeded"
# Guest.expect sees arbitrary UART chunks; a number is complete only at newline.
ELAPSED = rb"wasm: deadline elapsed ms=(\d+)\r?\n"
TIMEOUT_MS = 100


def exercise(g, result, arch):
    g.expect(rb"\[KIRA FS\] KiraFS mounted", 0, 90)
    g.expect(re.escape(PROMPT), 0)
    g.command("ai observe")
    engine = rb"wasm: x86-64 native code, \d+ bytes \(JIT\)" if arch == "x86" \
        else rb"wasm: interpreter mode"

    def run(command, code, budget=None):
        start = g.command(command + " " + MODULE)
        pid = int(g.expect(SPAWN, start)[1])
        mode = g.expect(engine, start)
        accepted = re.findall(rb"wasm: execution budget ms=(\d+)", g.data[start:start + mode.start()])
        expected = [] if budget is None else [str(budget).encode()]
        if accepted != expected:
            raise RuntimeError(f"runtime budget {accepted!r} did not match launcher {expected!r}")
        begin = start + mode.end() + g.expect(BEGIN, start + mode.end()).end()
        data = {"pid": pid, "code": code}
        if code:
            stopped = g.expect(STOP, begin)
            after_stop = begin + stopped.end()
            duration = int(g.expect(ELAPSED, after_stop)[1])
            if not TIMEOUT_MS <= duration < 1200:
                raise RuntimeError(f"budget did not bound the 2500 ms host wait: {duration} ms")
            if re.search(DONE, g.data[begin:after_stop]):
                raise RuntimeError("timed-out program reached its ordinary completion marker")
            data["elapsed_ms"] = duration
            end = after_stop
        else:
            end = begin + g.expect(DONE, begin).end()
        pattern = EXIT.replace(rb"(\d+)", str(pid).encode(), 1)
        if code:
            pattern = pattern.replace(b"exit code 0", f"exit code {code}".encode(), 1)
        data["pages_returned"] = int(g.expect(pattern, end)[1])
        return data

    result["unbounded"] = run("wasm", 0)
    result["ample"] = run("wasm-timeout 6000", 0, 6000)
    baseline = g.settled()
    result["baseline"] = dict(zip(FIELDS, baseline))
    result["timed_out"] = run(f"wasm-timeout {TIMEOUT_MS}", 124, TIMEOUT_MS)
    result["after_timeout"] = dict(zip(FIELDS, g.settled(baseline)))
    result["fresh"] = run("wasm", 0)
    result["after_fresh"] = dict(zip(FIELDS, g.settled(baseline)))
    if len({result[k]["pid"] for k in ("unbounded", "ample", "timed_out", "fresh")}) != 4:
        raise RuntimeError("expected four distinct PIDs")


def run(a):
    a.out.mkdir(parents=True, exist_ok=True)
    obj = a.out / "kvrtimed.o"
    module = a.out / "kvrtimed.wasm"
    disk = a.out / "work.disk"
    result = {"arch": a.arch, "ok": False}
    try:
        subprocess.run(["clang", "--target=wasm32", "-O2", "-ffreestanding", "-fno-builtin",
                        "-I", ROOT / "userland/wasm", "-c",
                        ROOT / "tests/kvr_deadline.c", "-o", obj], check=True)
        subprocess.run(["wasm-ld", "--no-entry", "--export=kmain", "-z", "stack-size=65536",
                        "--initial-memory=131072", obj, "-o", module], check=True)
        result["module_sha256"] = hashlib.sha256(module.read_bytes()).hexdigest()
        shutil.copyfile(a.disk, disk)
        subprocess.run([a.kfstool, disk, "put", MODULE, module], check=True)
        args = (["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-vga", "std",
                 "-boot", "order=d", "-cdrom", str(a.image)] if a.arch == "x86" else
                ["qemu-system-aarch64", "-machine", "virt,gic-version=3,accel=tcg",
                 "-cpu", "cortex-a72", "-kernel", str(a.image)])
        common = ["-m", "128", "-smp", "2", "-display", "none", "-monitor", "none",
                  "-serial", "stdio", "-nic", "none",
                  "-drive", f"file={disk},id=data,format=raw,if=none",
                  "-device", "virtio-blk-pci,drive=data,disable-legacy=on"]
        with (a.out / "serial.log").open("wb") as serial, (a.out / "qemu.log").open("wb") as qlog:
            with subprocess.Popen(args + common, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=qlog) as process:
                try:
                    exercise(Guest(process, serial), result, a.arch)
                    result["ok"] = True
                finally:
                    if process.poll() is None:
                        process.terminate()
                        try:
                            process.wait(10)
                        except subprocess.TimeoutExpired:
                            process.kill()
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        result["error"] = str(error)
    finally:
        disk.unlink(missing_ok=True)
        obj.unlink(missing_ok=True)
        (a.out / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"{a.arch} KVR voluntary execution deadline: " + json.dumps(result))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--arch", choices=("x86", "arm64"), required=True)
    p.add_argument("--image", type=Path, required=True)
    p.add_argument("--disk", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--kfstool", type=Path, default=ROOT / "tools/kfstool")
    raise SystemExit(run(p.parse_args()))
