#!/usr/bin/env python3
"""Exercise the offline Forge proof against a real kfstool and disposable disk."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main(kfstool):
    with tempfile.TemporaryDirectory() as work:
        path = Path(work)
        image = path / "proof.disk"
        base = [sys.executable, ROOT / "tools/forge_local_proof.py",
                "--kfstool", kfstool, "--image", image]

        def call(*args, fail=False):
            p = subprocess.run(base + list(args), capture_output=True, timeout=30)
            if (p.returncode != 0) != fail:
                raise RuntimeError(f"unexpected status {p.returncode}: {args}\n{p.stdout!r}\n{p.stderr!r}")
            return None if fail else json.loads(p.stdout)

        first, second = path / "first.elf", path / "second.elf"
        for generation, target in enumerate((first, second)):
            # Normal freestanding ELF. The offline proof never executes it.
            source = f"volatile int generation = {generation}; void _start(void) {{ (void)generation; }}"
            subprocess.run(["gcc", "-x", "c", "-nostdlib", "-fno-pie", "-no-pie",
                            "-Wl,-e,_start", "-o", target, "-"],
                           input=source.encode(), check=True)
        a, b = [hashlib.sha256(p.read_bytes()).hexdigest() for p in (first, second)]
        assert a != b
        assert call("init", "--arch", "x86_64")["active"] is None
        call("init", "--arch", "x86_64", fail=True)
        assert call("publish", "--elf", first, "--sha256", a)["active"] == a
        call("publish", "--elf", second, "--sha256", a, fail=True)
        assert call("status")["active"] == a
        state = call("publish", "--elf", second, "--sha256", b)
        assert state["active"] == b and state["previous"] == a
        assert call("status") == state
        state = call("rollback")
        assert state["active"] == a and state["previous"] is None
        assert call("status") == state
        call("rollback", fail=True)
        assert call("status") == state
        print("Offline KiraFS init, pinned publish, reopen and one rollback: PASS")


if __name__ == "__main__":
    if len(sys.argv) > 1:
        main(Path(sys.argv[1]).resolve())
    else:
        with tempfile.TemporaryDirectory(prefix="forge-kfstool-") as work:
            kfstool = Path(work) / "kfstool"
            subprocess.run(["gcc", "-O1", "-Wall", "-DKFS_NO_THREADS", "-I.", "-Iarch/x86_64",
                            "-o", kfstool, "tools/kfstool.c", "kfs.c", "store.c", "sha256.c"],
                           cwd=ROOT, timeout=60, check=True)
            main(kfstool)
