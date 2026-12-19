#!/usr/bin/env python3
"""Boot the stock GRUB ISO in saved and one-boot modes; one-boot overrides must not change KiraFS."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import time

from virtio_gpu_vm import QMP, PROMPT, SHELL, serial_command, wait_serial

MENU = b"Kira OS (saved startup profile)"
CONSOLE = b"Console boot requested; graphical shell not started."


def run(a, label, profile, menu, desktop):
    out = a.out / label
    out.mkdir(parents=True, exist_ok=True)
    seed = out / "profile"
    seed.write_bytes(profile)
    disk = out / "disk.img"
    shutil.copyfile(a.disk, disk)
    subprocess.run([a.kfstool, disk, "put", "/var/boot-profile", seed], check=True)

    rx = out / "uart.in"
    tx = out / "uart.out"
    serial = out / "serial.log"
    serial.write_bytes(b"")
    for fifo in (rx, tx):
        fifo.unlink(missing_ok=True)
        os.mkfifo(fifo, 0o600)
    args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-m", "256", "-smp", "2",
            "-boot", "order=d", "-cdrom", str(a.image), "-display", "none", "-monitor", "none",
            "-vga", "std", "-nic", "none", "-qmp", "stdio",
            "-chardev", "pipe,id=serial,path=" + str(out / "uart") + ",logfile=" + str(serial),
            "-serial", "chardev:serial", "-drive", f"file={disk},id=data,format=raw,if=none",
            "-device", "virtio-blk-pci,drive=data,disable-legacy=on"]
    flash = out / "ovmf-vars.fd"
    if a.ovmf_code:
        shutil.copyfile(a.ovmf_vars, flash)
        args += ["-drive", f"if=pflash,unit=0,format=raw,readonly=on,file={a.ovmf_code}",
                 "-drive", f"if=pflash,unit=1,format=raw,file={flash}"]
    try:
        with rx.open("r+b", buffering=0) as guest_in, tx.open("r+b", buffering=0) as guest_out, \
             (out / "qemu.log").open("wb") as err:
            os.set_blocking(guest_out.fileno(), False)
            with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=err) as p:
                try:
                    m = QMP(p)
                    wait_serial(p, serial, lambda d: MENU in d, "GRUB profile menu", seconds=25, uart=guest_out)
                    if menu:
                        time.sleep(0.65)       # allow local terminal paint and the keyboard loop
                        if label == "desktop-override":
                            m.call("screendump", filename=str(out / "startup-menu.ppm"))
                        for _ in range(menu):
                            m.call("send-key", keys=[{"type": "qcode", "data": "down"}])
                            time.sleep(0.18)
                        m.call("send-key", keys=[{"type": "qcode", "data": "ret"}])
                    choice = SHELL if desktop else CONSOLE
                    boot = wait_serial(p, serial, lambda d: PROMPT in d, label, seconds=30, uart=guest_out)
                    if choice not in boot or (CONSOLE if desktop else SHELL) in boot:
                        raise RuntimeError(f"{label}: wrong graphical/console boot profile")
                    saved = b"saved console" if profile == b"C" else b"saved desktop"
                    serial_command(p, serial, guest_in, guest_out, b"bootmode\r",
                                   lambda d: b"bootmode: " + saved in d and PROMPT in d)
                    serial_command(p, serial, guest_in, guest_out, b"status\r",
                                   lambda d: b"[STATUS] uptime ticks:" in d and PROMPT in d)
                    m.call("quit")
                    p.wait(timeout=10)
                    return {"case": label, "desktop": desktop, "stored_profile_unchanged": True}
                finally:
                    if p.poll() is None:
                        p.terminate()
                        p.wait(timeout=5)
    finally:
        for path in (rx, tx, disk, seed, flash):
            path.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", type=lambda p: Path(p).resolve(strict=True), required=True)
    parser.add_argument("--disk", type=lambda p: Path(p).resolve(strict=True), required=True)
    parser.add_argument("--kfstool", type=lambda p: Path(p).resolve(strict=True), required=True)
    parser.add_argument("--out", type=lambda p: Path(p).resolve(), required=True)
    parser.add_argument("--ovmf-code", type=lambda p: Path(p).resolve(strict=True))
    parser.add_argument("--ovmf-vars", type=lambda p: Path(p).resolve(strict=True))
    a = parser.parse_args()
    if bool(a.ovmf_code) != bool(a.ovmf_vars):
        parser.error("--ovmf-code and --ovmf-vars must be specified together")
    a.out.mkdir(parents=True, exist_ok=True)
    outcome = {"ok": False, "cases": []}
    try:
        for label, saved, item, desktop in (("saved-console", b"C", 0, False),
                                             ("desktop-override", b"C", 1, True),
                                             ("console-override", b"D", 2, False),
                                             ("desktop-recovery", b"C", 3, True)):
            outcome["cases"].append(run(a, label, saved, item, desktop))
        outcome["ok"] = True
    except (OSError, RuntimeError, subprocess.SubprocessError) as err:
        outcome["error"] = str(err)
    (a.out / "result.json").write_text(json.dumps(outcome, indent=2) + "\n", encoding="utf-8")
    print("GRUB: saved, desktop, console, and recovery entries passed" if outcome["ok"] else outcome["error"])
    return 0 if outcome["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
