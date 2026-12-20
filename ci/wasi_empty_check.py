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

from typing import NamedTuple

from memory_vm import Guest, PROMPT, _EXIT_STATUS
from wasm_bulk_vm import ENGINE, ROOT, SPAWN, USER, qemu_args


class Fixture(NamedTuple):
    stem: str
    digest: str
    payload: bytes
    status: int
    imports: int
    guest_runs: int = 1

    @property
    def module(self):
        return f"/wasm/{self.stem}.wasm"

    @property
    def finish(self):
        return rb"wasm: finished with code %d in \d+ ms\r?\n" % self.status


FIXTURES = {
    "empty": Fixture("wasi_empty_context",
                     "5e7338cf2e2a4037d67fe86443b1a63350ea8ce711f358584cbbdde3e1a241f6",
                     b"wasi: empty argv and environ", 7, 6),
    "writable": Fixture("wasi_writable_stdio",
                        "330923f2a499ce325e068abfae3d1188761967816a0d04ba95a16a400b125ed3",
                        b"wasi: writable stdio", 0, 3),
    "fresh": Fixture("wasi_fresh_stdio",
                     "5ad0c90c155be651753c7ddaba0b361ceaca36266df29a23bc8ece98a3d8a6fd",
                     b"wasi: stdout ready\nwasi: stderr ready", 0, 3, 2),
    "monotonic": Fixture("wasi_monotonic_clock",
                         "01dbe3a752cbe4b62d298939e008daf63e1d112ec4263b19c12877391149ddc7",
                         b"wasi: monotonic samples ordered", 0, 3),
    "seek": Fixture("wasi_console_seek",
                    "5aa1d8b44820c4a171ebb9e1667581b26ddb5ceb8c52417f35fa68a8922ec432",
                    b"wasi: console remains writable", 0, 3),
}


def fixture(out, spec=FIXTURES["empty"]):
    path = out / Path(spec.module).name
    subprocess.run([sys.executable, ROOT / "tests" / f"{spec.stem}.py", path], check=True)
    if hashlib.sha256(path.read_bytes()).hexdigest() != spec.digest:
        raise RuntimeError(f"{spec.stem} fixture checksum changed")
    return path


def host_mode(a, path, result, spec=FIXTURES["empty"]):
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
        exact = (rb"wasm: " + re.escape(os.fsencode(path)) + (rb" - 1 functions, %d imports, memory 64 KB\n" % spec.imports)
                 + b"(" + ENGINE[arch] + b")" + re.escape(spec.payload) + rb"\n" + spec.finish)
        match = re.fullmatch(exact, p.stdout)
        if p.returncode != spec.status or not match or p.stderr:
            raise RuntimeError(f"host {mode}: unexpected transcript or status {p.returncode}")
        result["engines"][mode] = match[1].strip().decode("ascii")


def guest_exercise(g, arch, result, spec=FIXTURES["empty"]):
    g.expect(rb"\[KIRA FS\] KiraFS mounted", 0, 90)
    g.expect(re.escape(PROMPT), 0)
    g.command("ai observe")
    if spec.guest_runs == 1:
        result.update(guest_launch(g, arch, spec))
        return
    result["launches"] = []
    pids = set()
    for _ in range(spec.guest_runs):
        launch = guest_launch(g, arch, spec)
        if launch["pid"] in pids:
            raise RuntimeError(f"guest reused process PID {launch['pid']}")
        pids.add(launch["pid"])
        result["launches"].append(launch)


def guest_launch(g, arch, spec):
    start = g.command(f"wasm {spec.module}")
    spawned = g.expect(SPAWN, start)
    pid = int(spawned[1])
    scan = start + spawned.end()
    user = USER % pid
    engine = g.expect(rb"\n" + user + b"(" + ENGINE[arch] + b")", scan)
    pos = scan + engine.end()
    payload = b"".join(user + re.escape(line) + rb"\r?\n" for line in spec.payload.split(b"\n"))
    output = g.expect(rb"\A" + payload, pos)
    pos += output.end()
    finish = g.expect(rb"\A" + user + spec.finish, pos)
    pos += finish.end()
    cleanup = g.expect((_EXIT_STATUS % spec.status).replace(rb"(\d+)", str(pid).encode(), 1)
                       + rb"\.\r?\n", pos)
    trace = g.data[start:pos + cleanup.end()]
    if b"wasm: stopped:" in trace or re.search(ENGINE["arm64" if arch == "x86" else "x86"], trace):
        raise RuntimeError("guest trapped or selected unexpected engine")
    return dict(engine=engine[1].strip().decode("ascii"), pid=pid, exit_code=spec.status,
                pages_returned=int(cleanup[1]), payload=spec.payload.decode("ascii") + "\n")


def guest_mode(a, path, result, spec=FIXTURES["empty"]):
    with tempfile.TemporaryDirectory(prefix="wasi-empty-", dir=a.out) as temp:
        disk = Path(temp) / "work.disk"
        shutil.copyfile(a.disk, disk)
        subprocess.run([a.kfstool, disk, "put", spec.module, path], check=True)
        if subprocess.check_output([a.kfstool, disk, "cat", spec.module]) != path.read_bytes():
            raise RuntimeError("guest disk did not preserve the exact fixture")
        with (a.out / "serial.log").open("wb") as serial, (a.out / "qemu.log").open("wb") as qlog:
            with subprocess.Popen(qemu_args(a, disk), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=qlog) as process:
                try:
                    guest_exercise(Guest(process, serial), a.arch, result, spec)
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
        mode.add_argument("--fixture", choices=tuple(FIXTURES), default="empty")
        mode.add_argument("--out", type=Path, required=True)
    a = parser.parse_args()
    a.out = a.out.resolve()
    a.out.mkdir(parents=True, exist_ok=True)
    result = {"mode": a.mode, "ok": False}
    if a.mode == "guest":
        result["arch"] = a.arch
    try:
        spec = FIXTURES[a.fixture]
        path = fixture(a.out, spec)
        result["module_sha256"] = spec.digest
        (host_mode if a.mode == "host" else guest_mode)(a, path, result, spec)
        result["ok"] = True
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        result["error"] = str(error)
    (a.out / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(result))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
