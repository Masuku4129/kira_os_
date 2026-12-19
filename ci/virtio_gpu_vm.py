#!/usr/bin/env python3
"""Check built-in VirtIO 2D and boot fallbacks without passthrough or 3D."""
import argparse
import json
import os
from pathlib import Path
import re
import select
import shutil
import tempfile
import subprocess
import time

PROMPT = "кира> ".encode()
SHELL = b"[KIRA DISPLAY] Shell online"
SCANOUT = re.compile(rb"\[KIRA GPU\] virtio-gpu: (\d+)x(\d+) 2D scanout")
SAVED = re.compile(rb"Saved resolution applied: (\d+)x(\d+)")
FATAL = re.compile(rb"\[KIRA (?:KERNEL PANIC|FATAL|VMM ERROR)\]")


def wait_serial(process, path, predicate, what, start=0, seconds=60, uart=None):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        while uart is not None and uart.read(65536):
            pass
        data = path.read_bytes()[start:]
        if FATAL.search(data):
            raise RuntimeError(f"guest panic while waiting for {what}")
        if predicate(data):
            return data
        if process.poll() is not None:
            raise RuntimeError(f"QEMU exited while waiting for {what}")
        time.sleep(0.10)
    raise RuntimeError(f"timeout waiting for {what}")


class QMP:
    def __init__(self, process):
        self.p = process
        self.buf = bytearray()
        if "QMP" not in self.read(time.monotonic() + 10):
            raise RuntimeError("QMP greeting missing")
        self.call("qmp_capabilities")

    def read(self, deadline):
        while time.monotonic() < deadline:
            newline = self.buf.find(b"\n")
            if newline >= 0:
                line = self.buf[:newline]
                del self.buf[:newline + 1]
                return json.loads(line)
            if select.select([self.p.stdout], [], [], max(0, deadline - time.monotonic()))[0]:
                data = os.read(self.p.stdout.fileno(), 65536)
                if not data:
                    raise RuntimeError("QMP closed")
                self.buf.extend(data)
        raise RuntimeError("QMP response timeout")

    def call(self, cmd, **args):
        self.p.stdin.write(json.dumps({"execute": cmd, "arguments": args}).encode() + b"\n")
        self.p.stdin.flush()
        deadline = time.monotonic() + 10
        while True:
            msg = self.read(deadline)
            if "error" in msg:
                raise RuntimeError(f"{cmd}: {msg['error']}")
            if "return" in msg:
                return msg["return"]


def ppm_info(path, geometry):
    fields = path.read_bytes().split(b"\n", 3)
    if len(fields) != 4 or fields[0] != b"P6" or fields[2] != b"255":
        raise RuntimeError("malformed QEMU PPM")
    w, h = map(int, fields[1].split())
    pixels = fields[3]
    if (w, h) != geometry or len(pixels) != w * h * 3:
        raise RuntimeError(f"expected a complete {geometry} frame, received {(w, h)}")
    samples = len({pixels[i:i + 3] for i in range(0, len(pixels), 3 * 31)})
    return {"width": w, "height": h, "sample_colors": samples}


def serial_command(p, serial, guest_in, guest_out, cmdline, predicate):
    start = serial.stat().st_size
    while guest_out.read(65536):
        pass
    for byte in cmdline:
        guest_in.write(bytes((byte,)))
        time.sleep(0.006)
    return wait_serial(p, serial, predicate, "serial command response", start, 15, uart=guest_out)


def capture(qmp, frame, geometry):
    for _ in range(12):
        qmp.call("screendump", filename=str(frame))
        info = ppm_info(frame, geometry)
        if info["sample_colors"] >= 16:
            return info
        time.sleep(0.25)
    raise RuntimeError("no drawn desktop in captured scanout")


def file_read_back(p, serial, guest_in, guest_out):
    serial_command(p, serial, guest_in, guest_out, b"cat /gpu-smoke.txt\r",
                   lambda d: re.search(rb"\nkira-virtio-smoke\r?\n", d) and PROMPT in d)


def check_live_modes(p, qmp, out, serial, guest_in, guest_out, initial):
    def command(cmdline, phrase):
        return serial_command(p, serial, guest_in, guest_out, cmdline,
                              lambda d: phrase in d and PROMPT in d)

    def geometry(name, dims):
        frame = out / (name + ".ppm")
        last = None
        for _ in range(24):
            try:
                return capture(qmp, frame, dims)
            except RuntimeError as err:
                last = err
                time.sleep(0.10)
        raise RuntimeError(f"{name}: {last}")

    def preview(mode, dims):
        start = serial.stat().st_size
        command(b"screenmode " + mode + b"\r", b"screenmode: queued")
        wait_serial(p, serial, lambda d: b"Resolution preview " + mode in d,
                    "acknowledged resolution preview", start, 15, uart=guest_out)
        return geometry("mode-" + mode.decode(), dims)

    selected, other = ((1280, 800), (1024, 768)) if initial == (1024, 768) else ((1024, 768), (1280, 800))
    def mode_name(dims):
        return f"{dims[0]}x{dims[1]}".encode()
    chosen, alternate = mode_name(selected), mode_name(other)
    confirmed = preview(chosen, selected)
    file_read_back(p, serial, guest_in, guest_out)
    start = serial.stat().st_size
    command(b"screenmode keep\r", b"screenmode: queued")
    wait_serial(p, serial, lambda d: b"Resolution confirmed." in d,
                "mode confirmation", start, 8, uart=guest_out)
    wait_serial(p, serial, lambda d: b"Resolution preference saved." in d,
                "confirmed on-disk resolution", start, 8, uart=guest_out)
    command(b"cat /var/display-mode\r", b"KDM1:" + chosen)
    next_mode = preview(alternate, other)
    start = serial.stat().st_size
    wait_serial(p, serial, lambda d: b"Previous resolution restored." in d,
                "automatic revert after confirmation timeout", start, 24, uart=guest_out)
    reverted = geometry("mode-auto-revert", selected)
    file_read_back(p, serial, guest_in, guest_out)
    command(b"cat /var/display-mode\r", b"KDM1:" + chosen)
    start = serial.stat().st_size
    qmp.call("system_reset")
    wait_serial(p, serial, lambda d: SHELL in d and PROMPT in d and
                b"Saved resolution applied: " + chosen in d,
                "desktop with saved resolution after reset", start, 60, uart=guest_out)
    restored = geometry("mode-restored-after-reset", selected)
    file_read_back(p, serial, guest_in, guest_out)
    return {"confirmed": confirmed, "preview": next_mode, "automatic_revert": reverted,
            "restored_after_reset": restored}


def run(a, mode, disk=None, cold_saved=None):
    out = a.out / (mode + "-cold" if cold_saved else mode)
    out.mkdir(parents=True, exist_ok=True)
    uart = out / "uart"
    rx = uart.with_suffix(".in")
    tx = uart.with_suffix(".out")
    serial = out / "serial.log"
    log = out / "qemu.log"
    for path in (rx, tx):
        path.unlink(missing_ok=True)
        os.mkfifo(path, 0o600)
    serial.write_bytes(b"")
    cmd = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-vga", "none",
           "-boot", "order=d", "-cdrom", str(a.image)] if a.arch == "x86" else [
               "qemu-system-aarch64", "-machine", "virt,gic-version=3,accel=tcg",
               "-cpu", "cortex-a72", "-kernel", str(a.image)]
    if a.firmware:
        cmd += ["-L", a.firmware]
    cmd += ["-m", "256", "-smp", "2", "-display", "none", "-monitor", "none",
            "-qmp", "stdio", "-chardev", f"pipe,id=serial,path={uart},logfile={serial}",
            "-serial", "chardev:serial", "-nic", "none",
            "-drive", f"file={disk or a.disk},id=system,format=raw,if=none",
            "-device", "virtio-blk-pci,drive=system,disable-legacy=on"]
    if disk is None:
        cmd += ["-snapshot"]
    if mode == "virtio-2d":
        cmd += ["-device", "virtio-gpu-pci"]
    elif mode == "arm-ramfb":
        cmd += ["-device", "ramfb"]
    # Hold both FIFO endpoints. The output must be drained or a busy guest could block.
    try:
        with rx.open("r+b", buffering=0) as guest_in, tx.open("r+b", buffering=0) as guest_out, log.open("wb") as err:
            os.set_blocking(guest_out.fileno(), False)
            with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=err) as p:
                try:
                    qmp = QMP(p)
                    signs = ((b"[KIRA FS] KiraFS mounted", PROMPT) if mode == "serial-only" else
                             (b"[KIRA FS] KiraFS mounted", PROMPT, SHELL))
                    data = wait_serial(p, serial, lambda d: all(t in d for t in signs), "boot and console", uart=guest_out)
                    geometry = None
                    if mode == "virtio-2d":
                        match = SCANOUT.search(data)
                        if not match:
                            raise RuntimeError("desktop did not use VirtIO GPU")
                        saved = SAVED.search(data)
                        geometry = tuple(map(int, (saved or match).groups()))
                        if cold_saved and (not saved or geometry != cold_saved):
                            raise RuntimeError(f"cold boot did not restore {cold_saved}, got {geometry}")
                    elif mode == "arm-ramfb":
                        match = re.search(rb"\[KIRA FB\] ramfb: (\d+)x(\d+)", data)
                        if not match or SCANOUT.search(data):
                            raise RuntimeError("desktop did not use RAMFB")
                        geometry = tuple(map(int, match.groups()))
                    elif SCANOUT.search(data) or SHELL in data:
                        raise RuntimeError("serial-only boot unexpectedly brought up a display")
                    # A serial round trip makes a blank/test-only image insufficient.
                    serial_command(p, serial, guest_in, guest_out, b"write /gpu-smoke.txt kira-virtio-smoke\r",
                                   lambda d: "записано".encode() in d and PROMPT in d)
                    file_read_back(p, serial, guest_in, guest_out)
                    result = {"mode": mode + "-cold" if cold_saved else mode, "serial_round_trip": True}
                    if geometry:
                        result["frame"] = capture(qmp, out / "desktop.ppm", geometry)
                    if mode == "virtio-2d":
                        # Whole-guest reset tests a fresh scanout in the same VM;
                        # this deliberately does not claim live driver detach.
                        start = serial.stat().st_size
                        qmp.call("system_reset")
                        data = wait_serial(p, serial, lambda d: all(t in d for t in signs) and SCANOUT.search(d),
                                           "desktop after QEMU reset", start, uart=guest_out)
                        new_mode = tuple(map(int, (SAVED.search(data) or SCANOUT.search(data)).groups()))
                        if new_mode != geometry:
                            raise RuntimeError(f"GPU mode changed after reset: {geometry} to {new_mode}")
                        file_read_back(p, serial, guest_in, guest_out)
                        result["after_reset"] = capture(qmp, out / "after-reset.ppm", geometry)
                        if a.runtime_mode and not cold_saved:
                            result["live_modes"] = check_live_modes(p, qmp, out, serial, guest_in, guest_out, geometry)
                    if FATAL.search(serial.read_bytes()):
                        raise RuntimeError("guest panic before shutdown")
                    qmp.call("quit")
                    p.wait(timeout=10)
                    if p.returncode != 0:
                        raise RuntimeError(f"QEMU exited with {p.returncode}")
                    return result
                finally:
                    if p.poll() is None:
                        p.terminate()
                        try:
                            p.wait(timeout=5)
                        except subprocess.TimeoutExpired:
                            p.kill()
    finally:
        rx.unlink(missing_ok=True)
        tx.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--arch", choices=("x86", "arm64"), required=True)
    parser.add_argument("--image", type=lambda p: Path(p).resolve(strict=True), required=True)
    parser.add_argument("--disk", type=lambda p: Path(p).resolve(strict=True), required=True)
    parser.add_argument("--out", type=lambda p: Path(p).resolve(), required=True)
    parser.add_argument("--firmware")
    parser.add_argument("--runtime-mode", action="store_true")
    a = parser.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    result = {"arch": a.arch, "ok": False, "cases": []}
    try:
        modes = ["virtio-2d", "serial-only"]
        if a.arch == "arm64":
            modes.append("arm-ramfb")
        for mode in modes:
            if mode != "virtio-2d" or not a.runtime_mode:
                result["cases"].append(run(a, mode))
                continue
            with tempfile.TemporaryDirectory(prefix="mode-disk-", dir=a.out) as temp:
                disk = Path(temp) / "system.img"
                shutil.copyfile(a.disk, disk)
                live = run(a, mode, disk=disk)
                result["cases"].append(live)
                confirmed = live["live_modes"]["confirmed"]
                result["cases"].append(run(a, mode, disk=disk,
                    cold_saved=(confirmed["width"], confirmed["height"])))
        result["ok"] = True
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as err:
        result["error"] = str(err)
    finally:
        (a.out / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"{a.arch}: " + (f"{len(result['cases'])} GPU and fallback cases passed" if result["ok"] else result["error"]))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
