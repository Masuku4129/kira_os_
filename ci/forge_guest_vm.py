#!/usr/bin/env python3
"""Exercise native Forge inside a real KIRA guest using a private image copy."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from memory_vm import Guest, PROMPT
from wasm_bulk_vm import ROOT, qemu_args

CANDIDATE = "/data/forge/candidate.elf"
STAGED = "/data/forge/staged.elf"


def check(g, command, line, code):
    start = g.command(command)
    spawn = g.expect(rb"\[KIRA PROC\] pid ([1-9]\d*) 'forge' started from ELF:", start)
    pid = int(spawn[1])
    output = g.expect(rb"\[USER pid %d\] " % pid + re.escape(line) + rb"\r?\n", start + spawn.end())
    done = g.expect(
        rb"\[KIRA PROC\] pid %d 'forge' finished, exit code %d, " % (pid, code)
        + rb"address space destroyed \(([1-9]\d*) pages returned to PMM\)\.\r?\n",
        start + spawn.end() + output.end(),
    )
    return {"pid": pid, "exit_code": code, "pages_returned": int(done[1])}


def run(a):
    a.out.mkdir(parents=True, exist_ok=True)
    result = {"arch": a.arch, "ok": False}
    try:
        with tempfile.TemporaryDirectory(prefix="forge-guest-", dir=a.out) as temp:
            disk = Path(temp) / "work.disk"
            shutil.copyfile(a.disk, disk)

            def tool(*args):
                return subprocess.check_output([a.kfstool, disk, *args], timeout=15)

            # Reuse a built native app as inspectable bytes; never run it.
            demo = tool("cat", "/bin/demo")
            source = Path(temp) / "candidate.elf"
            source.write_bytes(demo)
            tool("put", CANDIDATE, source)
            pin = hashlib.sha256(demo).hexdigest()
            wrong = ("0" if pin[0] != "0" else "1") + pin[1:]
            result["candidate_sha256"] = pin
            with (a.out / "serial.log").open("wb") as serial, (a.out / "qemu.log").open("wb") as qlog:
                with subprocess.Popen(qemu_args(a, disk), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                      stderr=qlog) as process:
                    try:
                        g = Guest(process, serial)
                        g.expect(rb"\[KIRA FS\] KiraFS mounted", 0, 90)
                        g.expect(re.escape(PROMPT), 0)
                        g.command("ai observe")
                        result["inspect"] = check(g, f"run forge inspect {pin}",
                                                  b"forge: ELF header and operator pin matched; not staged", 0)
                        result["stage"] = check(g, f"run forge stage {pin}",
                                                b"forge: staged exact bytes privately; not installed", 0)
                        result["rejected_pin"] = check(g, f"run forge stage {wrong}",
                                                       b"forge: operator pin mismatch; not staged", 1)
                    finally:
                        if process.poll() is None:
                            process.terminate()
                            try:
                                process.wait(10)
                            except subprocess.TimeoutExpired:
                                process.kill()
                                process.wait()
            if tool("cat", STAGED) != demo or tool("cat", "/bin/demo") != demo:
                raise RuntimeError("staged or shipped bytes differ after reopening the private disk")
            result["staged_sha256"] = pin
        result["ok"] = True
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        result["error"] = str(error)
    (a.out / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(result))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--arch", choices=("x86", "arm64"), required=True)
    p.add_argument("--image", type=Path, required=True)
    p.add_argument("--disk", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--kfstool", type=Path, default=ROOT / "tools/kfstool")
    raise SystemExit(run(p.parse_args()))
