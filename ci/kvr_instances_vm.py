#!/usr/bin/env python3
"""KVR acceptance: overlap two ordinary instances on a private copied disk."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess

from memory_vm import EXIT, FIELDS, Guest, PROMPT

ROOT = Path(__file__).resolve().parents[1]
SPAWN = rb"\[KIRA PROC\] pid (\d+) 'wasm' started from ELF:"
BEGIN = rb"kvr: begin=([0-9a-f]{16})"
DONE = rb"kvr: done=([0-9a-f]{16}) state=([0-9a-f]{16})"
SALT = 0xD1B54A32D192ED03
STEP = 0x9E3779B97F4A7C15
MASK = (1 << 64) - 1
MODULE = "/wasm/kvrtwin.wasm"


def build(out):
    obj = out / "kvrtwin.o"
    wasm = out / "kvrtwin.wasm"
    subprocess.run(["clang", "--target=wasm32", "-O2", "-ffreestanding", "-fno-builtin",
                    "-I", ROOT / "userland/wasm", "-c",
                    ROOT / "tests/kvr_instances.c", "-o", obj], check=True)
    subprocess.run(["wasm-ld", "--no-entry", "--export=kmain", "-z", "stack-size=65536",
                    "--initial-memory=131072", obj, "-o", wasm], check=True)
    obj.unlink()
    return wasm


def exercise(g, result):
    g.expect(rb"\[KIRA FS\] KiraFS mounted", 0, 90)
    g.expect(re.escape(PROMPT), 0)
    g.command("ai observe")

    # Warm the same interpreter/JIT, output, and module paths before baselining.
    warm = g.command("wasm " + MODULE)
    g.expect(DONE, warm, 60)
    g.expect(EXIT, warm, 60)
    baseline = g.settled()
    result["baseline"] = dict(zip(FIELDS, baseline))

    first = g.command("wasm " + MODULE)
    g.expect(SPAWN, first)
    a = g.expect(BEGIN, first)
    second = g.command("wasm " + MODULE)
    g.expect(SPAWN, second)
    b = g.expect(BEGIN, second)
    if a[1] == b[1]:
        raise RuntimeError("instance seeds must differ")
    second_ready = second + b.end()
    if re.search(DONE + b"|" + EXIT, g.data[first:second_ready]):
        raise RuntimeError("the first instance completed before the second began")

    # Wait independently for both expected mutations and both matching exits.
    for seed in (a[1], b[1]):
        expected = (((int(seed, 16) ^ SALT) + STEP) & MASK)
        g.expect(rb"kvr: done=" + seed + b" state=" + f"{expected:016x}".encode(), second_ready)
    completed = set()
    for entry in re.finditer(SPAWN, g.data[first:second_ready]):
        completed.add(int(entry[1]))
    if len(completed) != 2:
        raise RuntimeError(f"wanted two distinct start PIDs, got {completed}")
    result["seeds"] = [a[1].decode(), b[1].decode()]
    result["pages_returned"] = {}
    for pid in sorted(completed):
        pattern = EXIT.replace(rb"(\d+)", str(pid).encode(), 1)
        pages = int(g.expect(pattern, second_ready, 60)[1])
        result["pages_returned"][pid] = pages
    result["after"] = dict(zip(FIELDS, g.settled(baseline)))


def run(a):
    a.out.mkdir(parents=True, exist_ok=True)
    disk = a.out / "work.disk"
    result = {"arch": a.arch, "ok": False}
    try:
        wasm = build(a.out)
        result["module_sha256"] = hashlib.sha256(wasm.read_bytes()).hexdigest()
        shutil.copyfile(a.disk, disk)
        subprocess.run([a.kfstool, disk, "put", MODULE, wasm], check=True)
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
                    exercise(Guest(process, serial), result)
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
        (a.out / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"{a.arch} KVR concurrent instances: " + json.dumps(result))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--arch", choices=("x86", "arm64"), required=True)
    p.add_argument("--image", type=Path, required=True)
    p.add_argument("--disk", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--kfstool", type=Path, default=ROOT / "tools/kfstool")
    raise SystemExit(run(p.parse_args()))
