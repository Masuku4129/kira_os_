#!/usr/bin/env python3
"""Exercise one explicitly selected input on a disposable disk."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess

from memory_vm import EXIT, FIELDS, Guest, PROMPT

ROOT = Path(__file__).resolve().parents[1]
MODULE = "/wasm/kvrsnap.wasm"
SPAWN = rb"\[KIRA PROC\] pid (\d+) 'wasm' started from ELF:"
A_READY = rb"kvr-data: A bytes=apples\r?\n"
B_READY = rb"kvr-data: B bytes=plums!\r?\n"
A_CLOSE = rb"kvr-data: A closed\r?\n"
B_STILL = rb"kvr-data: B still readable, exiting without close\r?\n"


def install(a, disk):
    obj = a.out / "kvrsnap.o"
    module = a.out / "kvrsnap.wasm"
    subprocess.run(["clang", "--target=wasm32", "-O2", "-ffreestanding", "-fno-builtin",
                    "-I", ROOT / "userland/wasm", "-c",
                    ROOT / "tests/kvr_data_guest.c", "-o", obj], check=True)
    subprocess.run(["wasm-ld", "--no-entry", "--export=kmain", "-z", "stack-size=65536",
                    "--initial-memory=131072", obj, "-o", module], check=True)
    obj.unlink()
    subprocess.run([a.kfstool, disk, "put", MODULE, module], check=True)
    for name, value in (("apples", b"apples"), ("plums", b"plums!"), ("long", b"x" * 16385)):
        p = a.out / "fixture.input"
        p.write_bytes(value)
        try:
            subprocess.run([a.kfstool, disk, "put", f"/data/snap-{name}", p], check=True)
        finally:
            p.unlink()
    return hashlib.sha256(module.read_bytes()).hexdigest()


def launch(g, arch, marker, name=None):
    cmd = f"wasm-data {MODULE} /data/snap-{name}" if name else f"wasm {MODULE}"
    start = g.command(cmd)
    mode = rb"wasm: x86-64 native code, \d+ bytes \(JIT\)" if arch == "x86" \
        else rb"wasm: interpreter mode"
    g.expect(mode, start)
    pid = int(g.expect(SPAWN, start)[1])
    ready = g.expect(marker, start)
    return start, pid, start + ready.end()


def pages(g, pid, at):
    pattern = EXIT.replace(rb"(\d+)", str(pid).encode(), 1) + rb"\.\r?\n"
    return int(g.expect(pattern, at)[1])


def pair(g, arch):
    a0, a, _ = launch(g, arch, A_READY, "apples")
    _, b, both = launch(g, arch, B_READY, "plums")
    if a == b or re.search(A_CLOSE + b"|" + EXIT, g.data[a0:both]):
        raise RuntimeError("two selected snapshots did not overlap")
    close = g.expect(A_CLOSE, both)
    after_close = both + close.end()
    g.expect(B_STILL, after_close)
    return {"a": {"pid": a, "pages": pages(g, a, after_close)},
            "b": {"pid": b, "pages": pages(g, b, after_close)}}


def exercise(g, result, arch):
    g.expect(rb"\[KIRA FS\] KiraFS mounted", 0, 90)
    g.expect(re.escape(PROMPT), 0)
    g.command("ai observe")
    _, no_grant, mark = launch(g, arch, rb"kvr-data: no input selected\r?\n")
    result["ungranted"] = {"pid": no_grant, "pages": pages(g, no_grant, mark)}
    result["warmup"] = pair(g, arch)
    baseline = g.settled()
    result["baseline"] = dict(zip(FIELDS, baseline))
    long_input = g.command(f"wasm-data {MODULE} /data/snap-long")
    g.expect(rb"wasm-data: input exceeds 16384 bytes\r?\n", long_input)
    result["after_oversize"] = dict(zip(FIELDS, g.settled(baseline)))
    if re.search(SPAWN, g.data[long_input:]):
        raise RuntimeError("oversized input unexpectedly started a process")
    result["overlap"] = pair(g, arch)
    result["after_pair"] = dict(zip(FIELDS, g.settled(baseline)))
    _, fresh, start = launch(g, arch, A_READY, "apples")
    close = g.expect(A_CLOSE, start)
    result["fresh"] = {"pid": fresh, "pages": pages(g, fresh, start + close.end())}
    result["after_fresh"] = dict(zip(FIELDS, g.settled(baseline)))
    last = result["overlap"]
    if len({no_grant, last["a"]["pid"], last["b"]["pid"], fresh}) != 4:
        raise RuntimeError("expected distinct process identities")


def run(a):
    a.out.mkdir(parents=True, exist_ok=True)
    disk = a.out / "work.disk"
    result = {"arch": a.arch, "ok": False}
    try:
        shutil.copyfile(a.disk, disk)
        result["module_sha256"] = install(a, disk)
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
        (a.out / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"{a.arch} KVR private data snapshot: " + json.dumps(result))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--arch", choices=("x86", "arm64"), required=True)
    p.add_argument("--image", type=Path, required=True)
    p.add_argument("--disk", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--kfstool", type=Path, default=ROOT / "tools/kfstool")
    raise SystemExit(run(p.parse_args()))
