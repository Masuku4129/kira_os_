#!/usr/bin/env python3
"""Check pinned WASM bulk-memory or bounded growth in a real QEMU guest.

Both architectures must execute the exact chosen host-conformance fixture. No production image is modified. The JSON result, fixture
and separate serial/QEMU logs remain in the output directory.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

from memory_vm import EXIT, Guest, PROMPT

ROOT = Path(__file__).resolve().parents[1]
MODULE = "/wasm/bulk_overlap.wasm"
EXPECTED_SHA256 = "e822b5e697004a8da4b29d9584fc11ea46d212f470597c65ed00d4c1acc75c44"
SPAWN = rb"\[KIRA PROC\] pid (\d+) 'wasm' started from ELF:"
ENGINE = {
    "x86": rb"wasm: x86-64 native code, [1-9]\d* bytes \(JIT\)\r?\n",
    "arm64": rb"wasm: interpreter mode\r?\n",
}
PAYLOAD = (b"ABABCDEF", b"CDEFGHGH", b"12!!!!78")
GROW_MODULE = "/wasm/wgrow-declared.wasm"
# Both disk artifacts in CI 50620067734 had these exact 772 module bytes.
GROW_SHA256 = "3b3c372d0ad9dcbd91334d4db7e24eae101d0f86eb4322c7c9af05c7e5dcbed1"
# Both disk artifacts in CI 50625528194 had these exact 771 module bytes.
CAP_MODULE = "/wasm/wgrow-runtime.wasm"
CAP_SHA256 = "5c198ea6dc81c1ffaea5f3a2862fd84c5a3d1c5f1dedd9429061b0d97ab6f16b"
GROW_PAYLOAD = (b"wgrow: successful growth, exact limit refusal and preserved data",)
# The payload must be contiguous and consist of entire lines.
USER = rb"\[USER pid %d\] "
FINISH = rb"wasm: finished with code 0 in \d+ ms\r?\n"


def install(kfstool, disk, out):
    subprocess.run([sys.executable, ROOT / "tests/wasm_gen.py", "bulk", out], check=True)
    artifact = out / "bulk_overlap.wasm"
    contents = artifact.read_bytes()
    digest = hashlib.sha256(contents).hexdigest()
    if digest != EXPECTED_SHA256:
        raise RuntimeError(f"bulk fixture checksum changed: {digest}")
    subprocess.run([kfstool, disk, "put", MODULE, artifact], check=True)
    stored = subprocess.check_output([kfstool, disk, "cat", MODULE])
    if stored != contents:
        raise RuntimeError("guest disk did not preserve the exact fixture bytes")
    return digest


def exercise(g, result, arch, module=MODULE, lines=PAYLOAD):
    g.expect(rb"\[KIRA FS\] KiraFS mounted", 0, 90)
    g.expect(re.escape(PROMPT), 0)
    g.command("ai observe")
    start = g.command(f"wasm {module}")
    spawned = g.expect(SPAWN, start)
    pid = int(spawned[1])
    user = USER % pid
    engine = g.expect(rb"(?:^|\n)" + user + ENGINE[arch], start + spawned.end())
    # Anchor the entire payload at the slice after the engine marker, rather than
    # looking for success strings anywhere in boot history or unrelated output.
    first = start + spawned.end() + engine.end()
    prefix = b"[USER pid %d] " % pid
    result["engine"] = engine[0].strip(b"\r\n").removeprefix(prefix).decode("ascii")
    result_pattern = rb"\A" + b"".join(user + re.escape(line) + rb"\r?\n" for line in lines)
    payload = g.expect(result_pattern, first)
    end = first + payload.end()
    finish = g.expect(rb"\A" + user + FINISH, end)
    end += finish.end()
    pattern = EXIT.replace(rb"(\d+)", str(pid).encode(), 1) + rb"\.\r?\n"
    cleanup = g.expect(pattern, end)
    end += cleanup.end()
    trace = g.data[start:end]
    if b"wasm: stopped:" in trace or re.search(ENGINE["arm64" if arch == "x86" else "x86"], trace):
        raise RuntimeError("guest selected unexpected engine or reported a trap")
    result.update(pid=pid, exit_code=0, pages_returned=int(cleanup[1]),
                  payload="".join(line.removeprefix(prefix).decode("ascii") + "\n"
                                  for line in payload[0].splitlines()))


def read_growth(kfstool, disk, out, module=GROW_MODULE, expected=GROW_SHA256):
    contents = subprocess.check_output([kfstool, disk, "cat", module])
    digest = hashlib.sha256(contents).hexdigest()
    if digest != expected:
        raise RuntimeError(f"prepackaged growth fixture checksum changed: {digest}")
    (out / Path(module).name).write_bytes(contents)
    return digest


def qemu_args(a, disk):
    kind = (["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-vga", "std",
             "-boot", "order=d", "-cdrom", str(a.image)] if a.arch == "x86" else
            ["qemu-system-aarch64", "-machine", "virt,gic-version=3,accel=tcg",
             "-cpu", "cortex-a72", "-kernel", str(a.image)])
    return kind + ["-m", "128", "-smp", "2", "-display", "none", "-monitor", "none",
                   "-serial", "stdio", "-nic", "none",
                   "-drive", f"file={disk},id=data,format=raw,if=none",
                   "-device", "virtio-blk-pci,drive=data,disable-legacy=on"]


def run(a):
    a.out.mkdir(parents=True, exist_ok=True)
    result = {"arch": a.arch, "ok": False}
    try:
        # Even on a mistaken output path, the copied disk cannot alias the input.
        with tempfile.TemporaryDirectory(prefix="wasm-bulk-", dir=a.out) as temp:
            disk = Path(temp) / "work.disk"
            shutil.copyfile(a.disk, disk)
            growth = a.fixture != "bulk"
            module = CAP_MODULE if a.fixture == "runtime-cap" else GROW_MODULE
            expected = CAP_SHA256 if a.fixture == "runtime-cap" else GROW_SHA256
            result["module_sha256"] = (read_growth(a.kfstool, disk, a.out, module, expected)
                                       if growth else install(a.kfstool, disk, a.out))
            with (a.out / "serial.log").open("wb") as serial, (a.out / "qemu.log").open("wb") as qlog:
                with subprocess.Popen(qemu_args(a, disk), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                      stderr=qlog) as process:
                    try:
                        exercise(Guest(process, serial), result, a.arch,
                                 module if growth else MODULE, GROW_PAYLOAD if growth else PAYLOAD)
                    finally:
                        if process.poll() is None:
                            process.terminate()
                            try:
                                process.wait(10)
                            except subprocess.TimeoutExpired:
                                process.kill()
                                process.wait()
        result["ok"] = True
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        result["error"] = str(error)
    (a.out / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"{a.arch} WASM {'runtime cap' if a.fixture == 'runtime-cap' else 'growth' if a.fixture == 'grow' else 'bulk-memory'}: " + json.dumps(result))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--fixture", choices=("bulk", "grow", "runtime-cap"), default="bulk")
    p.add_argument("--arch", choices=tuple(ENGINE), required=True)
    p.add_argument("--image", type=Path, required=True, help="x86 ISO or ARM64 kernel image")
    p.add_argument("--disk", type=Path, required=True, help="Built KiraFS disk (copied before use)")
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--kfstool", type=Path, default=ROOT / "tools/kfstool")
    raise SystemExit(run(p.parse_args()))
