#!/usr/bin/env python3
"""Boot the APK's actual ARM64 guest payload and smoke both installed native apps."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess

from memory_vm import Guest, PROMPT

DOZOR = re.compile(rb"\[USER pid ([1-9]\d*)\] dozor 1\.1\.0-source: memory=262144 bytes verified "
                   rb"samples=20 sleep_ticks=2 p50_ticks=([1-9]\d*) p95_ticks=([1-9]\d*) tick_ms=10\r?\n")
FORGE = re.compile(rb"\[USER pid ([1-9]\d*)\] forge: inspection and private staging only; nothing is installed\r?\n")
APPS = (("dozor", "/data/kcc/dozor", "runlocal dozor", "local-dozor", DOZOR, 64),
        ("forge", "/bin/forge", "run forge", "forge", FORGE, 1))


def boot_app(g, app):
    _, _, command, proc, marker, min_pages = app
    escaped = re.escape(proc.encode())
    start_rx = re.compile(rb"\[KIRA PROC\] pid ([1-9]\d*) '" + escaped + rb"' started from ELF:")
    exit_rx = re.compile(rb"\[KIRA PROC\] pid ([1-9]\d*) '" + escaped + rb"' finished, "
                         rb"exit code (\S+), address space destroyed \((\d+) pages returned to PMM\)\.")
    start = g.command(command)
    g.expect(start_rx, start, 30)
    g.expect(marker, start, 30)
    g.expect(exit_rx, start, 30)
    status = g.command("status")
    if not re.search(rb"\[STATUS\] uptime ticks: [1-9]\d*", g.data[status:]):
        raise RuntimeError(f"console did not answer after {proc}")
    transcript = g.data[start:status]
    rows = [list(rx.finditer(transcript)) for rx in (start_rx, marker, exit_rx)]
    if not all(len(matches) == 1 for matches in rows):
        raise RuntimeError(f"expected exactly one start, marker and cleanup for {proc}")
    launched, output, exited = (matches[0] for matches in rows)
    pid = int(launched[1])
    pages = int(exited[3])
    if not (launched.start() < output.start() < exited.start() and
            pid == int(output[1]) == int(exited[1]) and exited[2] == b"0" and pages >= min_pages):
        raise RuntimeError(f"wrong PID, order, status or pages for {proc}")
    if proc == "local-dozor" and int(output[3]) < int(output[2]):
        raise RuntimeError("Dozor p95 is below p50")
    return {"pid": pid, "exit_code": 0, "pmm_pages_returned": pages, "console_responsive": True}


def file_sha256(path):
    with path.open("rb") as file:
        sha = hashlib.sha256()
        for block in iter(lambda: file.read(1024 * 1024), b""):
            sha.update(block)
    return sha.hexdigest()


def run(a):
    a.out.mkdir(parents=True, exist_ok=False)
    disk = a.out / "guest.disk"
    result = {"ok": False, "apps": {}}
    try:
        # Never populate or modify the original APK payload. Validate and boot its copy.
        shutil.copyfile(a.disk, disk)
        with (a.out / "kfstool.log").open("wb") as kfs_log:
            for name, path, *_ in APPS:
                elf = subprocess.check_output([a.kfstool, str(disk), "cat", path],
                                              stderr=kfs_log, timeout=30)
                digest = hashlib.sha256(elf).hexdigest()
                if not elf.startswith(b"\x7fELF") or digest != getattr(a, name + "_sha256"):
                    raise RuntimeError(f"packaged {path} is missing, not ELF, or has wrong SHA-256")
                result["apps"][name] = {"path": path, "sha256": digest}
        if len({v["sha256"] for v in result["apps"].values()}) != len(APPS):
            raise RuntimeError("guest app payloads must be distinct")
        result["payload"] = {name: file_sha256(path)
                             for name, path in (("disk_sha256", disk), ("kernel_sha256", a.image))}
        args = ["qemu-system-aarch64", "-machine", "virt,gic-version=3,accel=tcg", "-cpu", "cortex-a72",
                "-kernel", str(a.image), "-m", "512", "-smp", "2", "-display", "none", "-monitor", "none",
                "-serial", "stdio", "-nic", "none",
                "-drive", f"file={disk},id=data,format=raw,if=none",
                "-device", "virtio-blk-pci,drive=data,disable-legacy=on"]
        if a.firmware:
            args.extend(("-L", a.firmware))
        with (a.out / "serial.log").open("wb") as serial, (a.out / "qemu.log").open("wb") as qlog:
            with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=qlog) as process:
                try:
                    g = Guest(process, serial)
                    g.expect(rb"\[KIRA FS\] KiraFS mounted", 0, 90)
                    g.expect(re.escape(PROMPT), 0)
                    g.command("ai observe")
                    for app in APPS:
                        result["apps"][app[0]].update(boot_app(g, app))
                    if len({v["pid"] for v in result["apps"].values()}) != len(APPS):
                        raise RuntimeError("guest apps did not launch as separate processes")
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
    print("APK ARM64 guest app smoke PASS" if result["ok"] else result.get("error", "failed"))
    return 0 if result["ok"] else 1


def digest(s):
    if not re.fullmatch(r"[a-f0-9]{64}", s):
        raise argparse.ArgumentTypeError("expected lowercase SHA-256")
    return s


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--image", type=Path, required=True, help="exact ARM64 kernel embedded in APK")
    p.add_argument("--disk", type=Path, required=True, help="exact KiraFS payload embedded in APK")
    p.add_argument("--dozor-sha256", type=digest, required=True, help="pinned built Dozor ELF digest")
    p.add_argument("--forge-sha256", type=digest, required=True, help="pinned built Forge ELF digest")
    p.add_argument("--out", type=Path, required=True, help="new directory for evidence")
    p.add_argument("--kfstool", default="tools/kfstool")
    p.add_argument("--firmware")
    raise SystemExit(run(p.parse_args()))
