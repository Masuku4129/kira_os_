#!/usr/bin/env python3
"""Verify one pinned positive WASI fixture in host or actual QEMU engines."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

from memory_vm import Guest, PROMPT, _EXIT_STATUS
from wasm_bulk_vm import ENGINE, ROOT, SPAWN, USER, qemu_args

MODULE = "/wasm/wasi_empty_context.wasm"
DIGEST = "5e7338cf2e2a4037d67fe86443b1a63350ea8ce711f358584cbbdde3e1a241f6"
PAYLOAD = b"wasi: empty argv and environ"
FINISH = rb"wasm: finished with code 7 in \d+ ms\r?\n"


def fixture(out):
    path = out / Path(MODULE).name
    subprocess.run([sys.executable, ROOT / "tests/wasi_empty_context.py", path], check=True)
    if hashlib.sha256(path.read_bytes()).hexdigest() != DIGEST:
        raise RuntimeError("empty WASI fixture checksum changed")
    return path


def host_mode(a, path, result):
    result["engines"] = {}
    for arch in ("x86", "arm64"):  # arm64-style forced interp, on the host CPU
        env = os.environ.copy()
        env.pop("WASM_NOJIT", None)
        if arch == "arm64":
            env["WASM_NOJIT"] = "1"
        p = subprocess.run([a.runner.resolve(), path], capture_output=True, env=env, timeout=30)
        mode = "jit" if arch == "x86" else "interpreter"
        (a.out / f"{mode}.stdout").write_bytes(p.stdout)
        (a.out / f"{mode}.stderr").write_bytes(p.stderr)
        exact = (rb"wasm: " + re.escape(os.fsencode(path)) + rb" - 1 functions, 6 imports, memory 64 KB\n"
                 + b"(" + ENGINE[arch] + b")" + re.escape(PAYLOAD) + rb"\n" + FINISH)
        match = re.fullmatch(exact, p.stdout)
        if p.returncode != 7 or not match or p.stderr:
            raise RuntimeError(f"host {mode}: unexpected transcript or status {p.returncode}")
        result["engines"][mode] = match[1].strip().decode("ascii")


def guest_exercise(g, arch, result):
    g.expect(rb"\[KIRA FS\] KiraFS mounted", 0, 90)
    g.expect(re.escape(PROMPT), 0)
    g.command("ai observe")
    start = g.command(f"wasm {MODULE}")
    spawned = g.expect(SPAWN, start)
    pid = int(spawned[1])
    scan = start + spawned.end()
    user = USER % pid
    engine = g.expect(rb"\n" + user + b"(" + ENGINE[arch] + b")", scan)
    pos = scan + engine.end()
    output = g.expect(rb"\A" + user + re.escape(PAYLOAD) + rb"\r?\n", pos)
    pos += output.end()
    finish = g.expect(rb"\A" + user + FINISH, pos)
    pos += finish.end()
    cleanup = g.expect((_EXIT_STATUS % 7).replace(rb"(\d+)", str(pid).encode(), 1)
                       + rb"\.\r?\n", pos)
    trace = g.data[start:pos + cleanup.end()]
    if b"wasm: stopped:" in trace or re.search(ENGINE["arm64" if arch == "x86" else "x86"], trace):
        raise RuntimeError("guest trapped or selected unexpected engine")
    result.update(engine=engine[1].strip().decode("ascii"), pid=pid, exit_code=7,
                  pages_returned=int(cleanup[1]), payload=PAYLOAD.decode("ascii") + "\n")


def guest_mode(a, path, result):
    with tempfile.TemporaryDirectory(prefix="wasi-empty-", dir=a.out) as temp:
        disk = Path(temp) / "work.disk"
        shutil.copyfile(a.disk, disk)
        subprocess.run([a.kfstool, disk, "put", MODULE, path], check=True)
        if subprocess.check_output([a.kfstool, disk, "cat", MODULE]) != path.read_bytes():
            raise RuntimeError("guest disk did not preserve the exact fixture")
        with (a.out / "serial.log").open("wb") as serial, (a.out / "qemu.log").open("wb") as qlog:
            with subprocess.Popen(qemu_args(a, disk), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=qlog) as process:
                try:
                    guest_exercise(Guest(process, serial), a.arch, result)
                finally:
                    if process.poll() is None:
                        process.terminate()
                        try:
                            process.wait(10)
                        except subprocess.TimeoutExpired:
                            process.kill()
                            process.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="mode", required=True)
    host = sub.add_parser("host")
    host.add_argument("--runner", type=Path, required=True, help="Native x86-64 KIRA wasm_host executable")
    guest = sub.add_parser("guest")
    guest.add_argument("--arch", choices=tuple(ENGINE), required=True)
    guest.add_argument("--image", type=Path, required=True)
    guest.add_argument("--disk", type=Path, required=True)
    guest.add_argument("--kfstool", type=Path, default=ROOT / "tools/kfstool")
    for mode in host, guest:
        mode.add_argument("--out", type=Path, required=True)
    a = parser.parse_args()
    a.out = a.out.resolve()
    a.out.mkdir(parents=True, exist_ok=True)
    result = {"mode": a.mode, "ok": False}
    if a.mode == "guest":
        result["arch"] = a.arch
    try:
        path = fixture(a.out)
        result["module_sha256"] = DIGEST
        (host_mode if a.mode == "host" else guest_mode)(a, path, result)
        result["ok"] = True
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        result["error"] = str(error)
    (a.out / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(result))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
