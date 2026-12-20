#!/usr/bin/env python3
"""Exercise the real exec adapter with an ordinary disposable host process."""
from pathlib import Path
import json
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
ADAPTER = ROOT / "native/forge_runner.c"


def main():
    with tempfile.TemporaryDirectory(prefix="forge native, ") as cwd:
        root = Path(cwd)
        native = root / "native"
        work = root / "guest"
        native.mkdir()
        work.mkdir()
        data = work / "qemu-data"
        data.mkdir()
        kernel, disk = [work / n for n in ("kira-arm64.img", "kira-arm64.disk")]
        kernel.write_bytes(b"kernel")
        disk.write_bytes(b"disk")
        runner = native / "libkira_runner.so"
        backend = native / "libkira_qemu.so"
        subprocess.run(["cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-o", runner, ADAPTER], check=True)
        args = [runner, "--kernel", kernel, "--disk", disk, "--memory-mib", "1024", "--smp", "2"]

        def run(argv):
            return subprocess.run(argv, cwd=work, capture_output=True, timeout=5)

        assert run(args).returncode == 69  # absent backend
        backend.write_text(
            "#!/usr/bin/python3\n"
            "import json,os,sys\n"
            "sys.stderr.write('ordinary backend diagnostic\\n')\n"
            "print(json.dumps([os.getpid(),os.getcwd(),sys.argv[1:],"
            "os.environ['LD_LIBRARY_PATH'],os.environ.get('FORGE_PARENT_SENTINEL')]),flush=True)\n"
            "sys.stdout.buffer.write(sys.stdin.buffer.read());sys.exit(23)\n",
            encoding="utf-8",
        )
        backend.chmod(0o700)
        assert run(args[:-1] + ["3"]).returncode == 64
        assert run([runner, "--kernel", disk, *args[3:]]).returncode == 64
        payload = b"ordinary \x00 input\r"
        env = os.environ | {"FORGE_PARENT_SENTINEL": "do-not-inherit"}
        with subprocess.Popen(args, cwd=work, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE) as p:
            out, err = p.communicate(payload, timeout=5)
            assert p.returncode == 23
            header, data_out = out.split(b"\n", 1)
            assert data_out == payload
            assert err == b"ordinary backend diagnostic\n"
            pid, child_cwd, flags, libpath, leaked = json.loads(header)
            assert pid == p.pid and child_cwd == str(work) and libpath == str(native) and leaked is None
            assert flags == [
                "-machine", "virt,gic-version=3,accel=tcg", "-cpu", "cortex-a72",
                "-kernel", str(kernel), "-append", "kira.boot=console", "-L", str(data),
                "-m", "1024", "-smp", "2", "-display", "none", "-monitor", "none",
                "-serial", "stdio", "-nic", "none", "-drive",
                f"file={str(disk).replace(',', ',,')},id=data,format=raw,if=none",
                "-device", "virtio-blk-pci,drive=data,disable-legacy=on",
            ]
        assert disk.read_bytes() == b"disk"
        print("Forge native adapter: fixed argv, comma escaping, same-PID exec, pipes and status PASS")


if __name__ == "__main__":
    main()
