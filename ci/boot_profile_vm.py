#!/usr/bin/env python3
"""Boot a real desktop, persist console, then return to desktop in QEMU."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import time

from memory_vm import Guest, PROMPT

GUI = rb"\[KIRA DISPLAY\] Shell online"
GPU = rb"\[KIRA GPU\] virtio-gpu: \d+x\d+ 2D scanout"
CONSOLE = rb"\[KIRA DISPLAY\] Console boot requested; graphical shell not started\."


def boot(g, start, desktop):
    g.expect(rb"\[KIRA FS\] KiraFS mounted", start, 90)
    g.expect(GUI if desktop else CONSOLE, start, 45)
    if desktop:
        g.expect(GPU, start, 15)
    g.expect(re.escape(PROMPT), start, 30)
    if not desktop and (re.search(GUI, g.data[start:]) or re.search(GPU, g.data[start:])):
        raise RuntimeError("console profile unexpectedly initialized the graphical driver")


def reboot(g):
    start = len(g.data)
    for value in b"reboot\r":
        g.p.stdin.write(bytes([value]))
        g.p.stdin.flush()
        time.sleep(0.008)
    return start


def run(a):
    a.out.mkdir(parents=True, exist_ok=True)
    disk = a.out / "profile.disk"
    shutil.copyfile(a.disk, disk)
    if a.arch == "x86":
        args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-vga", "none",
                "-boot", "order=d", "-cdrom", str(a.image)]
    else:
        args = ["qemu-system-aarch64", "-machine", "virt,gic-version=3,accel=tcg",
                "-cpu", "cortex-a72", "-kernel", str(a.image)]
    if a.firmware:
        args += ["-L", a.firmware]
    args += ["-m", "256", "-smp", "2", "-display", "none", "-monitor", "none",
             "-serial", "stdio", "-nic", "none", "-device", "virtio-gpu-pci",
             "-drive", f"file={disk},id=data,format=raw,if=none",
             "-device", "virtio-blk-pci,drive=data,disable-legacy=on"]
    result = {"arch": a.arch, "ok": False, "boots": []}
    try:
        with (a.out / "serial.log").open("wb") as serial, (a.out / "qemu.log").open("wb") as err:
            with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=err) as p:
                try:
                    g = Guest(p, serial)
                    boot(g, 0, True)
                    result["boots"].append("desktop")
                    g.expect(rb"bootmode: console saved for the next boot", g.command("bootmode console"), 15)
                    boot(g, reboot(g), False)
                    result["boots"].append("console")
                    g.expect(rb"bootmode: saved console", g.command("bootmode"), 15)
                    g.expect(rb"\[STATUS\] uptime ticks:", g.command("status"), 15)
                    g.expect(rb"bootmode: desktop saved for the next boot", g.command("bootmode desktop"), 15)
                    boot(g, reboot(g), True)
                    result["boots"].append("desktop")
                    g.expect(rb"bootmode: saved desktop", g.command("bootmode"), 15)
                    result["ok"] = True
                finally:
                    if p.poll() is None:
                        p.terminate()
                        try:
                            p.wait(timeout=5)
                        except subprocess.TimeoutExpired:
                            p.kill()
    except (OSError, RuntimeError) as err:
        result["error"] = str(err)
    finally:
        disk.unlink(missing_ok=True)
        (a.out / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"{a.arch}: " + ("desktop -> console -> desktop (PASS)" if result["ok"] else result["error"]))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--arch", choices=("x86", "arm64"), required=True)
    p.add_argument("--image", type=lambda p: Path(p).resolve(strict=True), required=True)
    p.add_argument("--disk", type=lambda p: Path(p).resolve(strict=True), required=True)
    p.add_argument("--out", type=lambda p: Path(p).resolve(), required=True)
    p.add_argument("--firmware")
    raise SystemExit(run(p.parse_args()))
