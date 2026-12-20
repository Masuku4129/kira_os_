#!/usr/bin/env python3
"""Real QEMU pointer-driven cooperative close of ordinary KVR windows."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

from memory_vm import EXIT, FIELDS, PROMPT, STAT
from virtio_gpu_vm import QMP, SCANOUT, SHELL, serial_command, wait_serial

ROOT = Path(__file__).resolve().parents[1]
MODULES = {"A": "/wasm/closea.wasm", "B": "/wasm/closeb.wasm"}
COLORS = {"A": b"\x13\xca\xe5", "B": b"\xe5\x2a\x91"}
SPAWN = re.compile(rb"\[KIRA PROC\] pid (\d+) 'wasm' started from ELF:")
INPUT = re.compile(rb"\[KIRA INPUT\] virtio-input: [^\r\n]*\(absolute pointer\)")
W, H = 96, 64
# wm.h: WM_PAD 10, WM_HEAD 36; wm.c: close control at x+18,y+18.
CLOSE_FROM_CONTENT = 8, -18


def build(out, label):
    module = out / Path(MODULES[label]).name
    obj = module.with_suffix(".o")
    flags = ["-DCLOSE_APP_B"] if label == "B" else []
    subprocess.run(["clang", "--target=wasm32", "-O2", "-ffreestanding", "-fno-builtin",
                    *flags, "-I", ROOT / "userland/wasm", "-c",
                    ROOT / "tests/kvr_gui_close.c", "-o", obj], check=True)
    subprocess.run(["wasm-ld", "--no-entry", "--export=kmain", "-z", "stack-size=65536",
                    "--initial-memory=131072", obj, "-o", module], check=True)
    obj.unlink()
    return module


def locate(path, width, height, color):
    tag, size, maximum, rgb = path.read_bytes().split(b"\n", 3)
    if tag != b"P6" or maximum != b"255" or tuple(map(int, size.split())) != (width, height):
        raise RuntimeError("unexpected QEMU PPM format")
    if len(rgb) != 3 * width * height:
        raise RuntimeError("incomplete QEMU scanout")
    left, top, right, bottom, count = width, height, -1, -1, 0
    start = 0
    while (idx := rgb.find(color, start)) >= 0:
        start = idx + 1
        if idx % 3:
            continue
        y, x = divmod(idx // 3, width)
        left, top, right, bottom = min(left, x), min(top, y), max(right, x), max(bottom, y)
        count += 1
    if not count:
        return None, False
    # The pointer can cover a small interior patch, not clip the window.
    if (right - left + 1, bottom - top + 1) == (W, H) and count >= W * H - 320:
        return (left, top), True
    return None, True  # Marker may be partially occluded.


class Desktop:
    def __init__(self, process, qmp, serial, guest_in, guest_out, out):
        self.p, self.qmp, self.serial, self.gin, self.gout, self.out = (
            process, qmp, serial, guest_in, guest_out, out)
        self.width = self.height = 0

    def wait(self, pred, name, start=0, seconds=30):
        return wait_serial(self.p, self.serial, pred, name, start, seconds, uart=self.gout)

    def start(self):
        data = self.wait(lambda d: b"KiraFS mounted" in d and PROMPT in d and SHELL in d
                         and SCANOUT.search(d) and INPUT.search(d), "desktop and VirtIO tablet", seconds=90)
        self.width, self.height = map(int, SCANOUT.search(data).groups())
        self.run("ai observe", lambda d: PROMPT in d)

    def run(self, cmd, pred):
        return serial_command(self.p, self.serial, self.gin, self.gout, (cmd + "\r").encode(), pred)

    def launch(self, label):
        ready = f"kvr-gui: {label} ready".encode()
        data = self.run("wasm " + MODULES[label], lambda d: ready in d and SPAWN.search(d))
        return int(SPAWN.search(data)[1])

    def frame(self, name, visible, absent=()):
        path = self.out / (name + ".ppm")
        for _ in range(50):
            self.qmp.call("screendump", filename=str(path))
            point, _ = locate(path, self.width, self.height, COLORS[visible])
            if point and not any(locate(path, self.width, self.height, COLORS[x])[1] for x in absent):
                return point
            time.sleep(0.1)
        raise RuntimeError(f"window {visible} not fully displayed (expected absent: {absent})")

    def click_close(self, point):
        x, y = (i + j for i, j in zip(point, CLOSE_FROM_CONTENT))
        if not (0 <= x < self.width and 0 <= y < self.height):
            raise RuntimeError("computed close button is outside display")
        events = [{"type": "abs", "data": {"axis": axis, "value": round(pos * 32767 / (extent - 1))}}
                  for axis, pos, extent in (("x", x, self.width), ("y", y, self.height))]
        self.qmp.call("input-send-event", events=events)
        for down in (True, False):
            self.qmp.call("input-send-event", events=[{"type": "btn", "data": {"button": "left", "down": down}}])
        return {"x": x, "y": y}

    def close(self, label, pid, point):
        start = self.serial.stat().st_size
        click = self.click_close(point)
        notice = f"kvr-gui: {label} cooperative close".encode()
        rx = re.compile(EXIT.replace(rb"(\d+)", str(pid).encode(), 1) + rb"\.\r?\n")
        data = self.wait(lambda d: notice in d and rx.search(d), f"{label} close and PID {pid} reclaimed", start)
        match = rx.search(data)
        if b"close wait expired" in data or data.find(notice) > match.start():
            raise RuntimeError("app did not voluntarily handle close before its ordinary exit")
        return {"label": label, "pid": pid, "code": 0, "pages": int(match[1]), "click": click}

    def settled(self, wanted=None):
        last = None
        for _ in range(10):
            time.sleep(1.05)
            data = self.run("memstat", lambda d: re.search(STAT, d) and PROMPT in d)
            sample = tuple(map(int, re.search(STAT, data).groups()))
            if sample == last and (wanted is None or sample == wanted):
                return sample
            last = sample
        raise RuntimeError(f"accounting did not settle: expected {wanted}, got {last}")


def cycle(vm, prefix):
    a = vm.launch("A")
    vm.frame(prefix + "-a", "A", absent=("B",))
    b = vm.launch("B")
    top = vm.frame(prefix + "-b-top", "B")
    results = [vm.close("B", b, top)]
    peer = vm.frame(prefix + "-a-survived", "A", absent=("B",))
    results.append(vm.close("A", a, peer))
    again = vm.launch("B")
    results.append(vm.close("B", again, vm.frame(prefix + "-fresh", "B", absent=("A",))))
    if len({a, b, again}) != 3:
        raise RuntimeError("expected three distinct PIDs")
    return results


def run(a):
    a.out.mkdir(parents=True, exist_ok=True)
    result = {"arch": a.arch, "ok": False, "module_sha256": {}}
    try:
        # Keep transient writable disk/FIFOs out of uploaded artifacts.
        with tempfile.TemporaryDirectory(prefix="kvr-gui-", dir=a.out) as temp:
            temp = Path(temp)
            disk, uart = temp / "disk", temp / "uart"
            shutil.copyfile(a.disk, disk)
            for label, remote in MODULES.items():
                module = build(a.out, label)
                result["module_sha256"][label] = hashlib.sha256(module.read_bytes()).hexdigest()
                subprocess.run([a.kfstool, disk, "put", remote, module], check=True)
            in_path, out_path = temp / "uart.in", temp / "uart.out"
            os.mkfifo(in_path, 0o600)
            os.mkfifo(out_path, 0o600)
            serial = a.out / "serial.log"
            serial.write_bytes(b"")
            args = (["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-vga", "none",
                     "-boot", "order=d", "-cdrom", str(a.image)] if a.arch == "x86" else
                    ["qemu-system-aarch64", "-machine", "virt,gic-version=3,accel=tcg",
                     "-cpu", "cortex-a72", "-kernel", str(a.image)])
            args += ["-m", "256", "-smp", "2", "-display", "none", "-monitor", "none",
                     "-qmp", "stdio", "-chardev", f"pipe,id=serial,path={uart},logfile={serial}",
                     "-serial", "chardev:serial", "-nic", "none",
                     "-drive", f"file={disk},id=data,format=raw,if=none",
                     "-device", "virtio-blk-pci,drive=data,disable-legacy=on",
                     "-device", "virtio-gpu-pci", "-device", "virtio-tablet-pci"]
            with in_path.open("r+b", buffering=0) as guest_in, out_path.open("r+b", buffering=0) as guest_out, \
                 (a.out / "qemu.log").open("wb") as err:
                os.set_blocking(guest_out.fileno(), False)
                with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=err) as p:
                    try:
                        qmp = QMP(p)
                        desktop = Desktop(p, qmp, serial, guest_in, guest_out, a.out)
                        desktop.start()
                        result["warmup"] = cycle(desktop, "warm")
                        baseline = desktop.settled()
                        result["baseline"] = dict(zip(FIELDS, baseline))
                        result["measured"] = cycle(desktop, "measured")
                        result["after"] = dict(zip(FIELDS, desktop.settled(baseline)))
                        qmp.call("quit")
                        if p.wait(timeout=10) != 0:
                            raise RuntimeError("QEMU exit was nonzero")
                        result["ok"] = True
                    finally:
                        if p.poll() is None:
                            p.terminate()
                            try:
                                p.wait(timeout=10)
                            except subprocess.TimeoutExpired:
                                p.kill()
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        result["error"] = str(error)
    finally:
        (a.out / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"{a.arch} KVR GUI cooperative close: " + json.dumps(result))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--arch", choices=("x86", "arm64"), required=True)
    p.add_argument("--image", type=lambda p: Path(p).resolve(strict=True), required=True)
    p.add_argument("--disk", type=lambda p: Path(p).resolve(strict=True), required=True)
    p.add_argument("--out", type=lambda p: Path(p).resolve(), required=True)
    p.add_argument("--kfstool", type=Path, default=ROOT / "tools/kfstool")
    raise SystemExit(run(p.parse_args()))
