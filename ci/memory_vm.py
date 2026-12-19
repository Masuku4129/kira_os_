#!/usr/bin/env python3
"""Run the same bounded memory-lifecycle check on x86-64 and ARM64 images."""
import argparse
import json
import os
from pathlib import Path
import re
import select
import shutil
import subprocess
import time

PROMPT = "кира> ".encode()
STAT = rb"memstat: free_kib=(\d+) used_blocks=(\d+) used_bytes=(\d+) slab_pages=(\d+) large_pages=(\d+)\r?\n"
FIELDS = ("free_kib", "used_blocks", "used_bytes", "slab_pages", "large_pages")
MEM_RESULT = rb"\[TEST\] (heap|PMM|VMM|VMM lifecycle): PASS"
WASM_RESULT = rb"wtest: fib\(24\)=46368 primes<20000=2262 sort=ad642057dcc4b702 switch=4148393079 ops=ba422c8d525a9aea sext=269715"
NONZERO_RESULT = rb"wexit: completed, returning status 7"
EXIT = rb"\[KIRA PROC\] pid (\d+) 'wasm' finished, exit code (%d), address space destroyed \(([1-9]\d*) pages returned to PMM\)"
FATAL = re.compile(rb"\[KIRA (?:KERNEL PANIC|FATAL|VMM ERROR)\]|\[TEST\] (?:heap|PMM|VMM|VMM lifecycle): FAIL")


class Guest:
    def __init__(self, process, log):
        self.p = process
        self.log = log
        self.data = bytearray()

    def expect(self, pattern, start, timeout=60):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            match = re.search(pattern, self.data[start:])
            if match:
                return match
            if select.select([self.p.stdout], [], [], 0.2)[0]:
                buf = os.read(self.p.stdout.fileno(), 16384)
                if not buf:
                    raise RuntimeError(f"QEMU serial closed before {pattern!r}")
                tail = max(0, len(self.data) - 128)
                self.data.extend(buf)
                self.log.write(buf)
                self.log.flush()
                if fatal := FATAL.search(self.data, tail):
                    # Save the remainder of an asynchronous diagnostic before stopping the guest.
                    until = time.monotonic() + 0.6
                    while time.monotonic() < until and select.select([self.p.stdout], [], [], 0.1)[0]:
                        more = os.read(self.p.stdout.fileno(), 16384)
                        if not more:
                            break
                        self.data.extend(more)
                        self.log.write(more)
                    self.log.flush()
                    detail = self.data[fatal.start():].splitlines()[0].decode("utf-8", errors="replace")
                    raise RuntimeError(f"guest memory run failed: {detail}")
        raise RuntimeError(f"timed out waiting for {pattern!r}")

    def command(self, name):
        start = len(self.data)
        for value in (name + "\r").encode():
            self.p.stdin.write(bytes([value]))
            self.p.stdin.flush()
            time.sleep(0.004)
        self.expect(re.escape(PROMPT), start)
        return start

    def snapshot(self):
        return tuple(map(int, self.expect(STAT, self.command("memstat")).groups()))

    def run_wasm(self, nonzero=False):
        module, marker, code = ("wexit", NONZERO_RESULT, 7) if nonzero else ("wtest", WASM_RESULT, 0)
        start = self.command(f"wasm /wasm/{module}.wasm")
        ran = self.expect(marker, start)
        pid, status, pages = map(int, self.expect(EXIT % code, start + ran.end()).groups())
        if status != code:
            raise RuntimeError(f"unexpected WASM exit status: {status}, wanted {code}")
        # Keep well below normal process admission limits; wait rather than change the policy.
        time.sleep(0.6)
        return pid, pages

    def memory_check(self):
        start = self.command("test mem")
        passed = set(re.findall(MEM_RESULT, self.data[start:]))
        if passed != {b"heap", b"PMM", b"VMM", b"VMM lifecycle"}:
            raise RuntimeError(f"missing guest memory results: {passed!r}")

    def settled(self, wanted=None):
        # The scheduler reaps deferred kernel stacks once per second.
        last = None
        for _ in range(8):
            time.sleep(1.05)
            sample = self.snapshot()
            if sample == last and (wanted is None or sample == wanted):
                return sample
            last = sample
        raise RuntimeError(f"accounting did not settle: expected {wanted}, got {last}")


def run(a):
    a.out.mkdir(parents=True, exist_ok=True)
    disk = a.out / "work.disk"
    shutil.copyfile(a.disk, disk)
    common = ["-m", str(a.memory), "-smp", "2", "-display", "none", "-monitor", "none",
              "-serial", "stdio", "-nic", "none", "-drive", f"file={disk},id=data,format=raw,if=none",
              "-device", "virtio-blk-pci,drive=data,disable-legacy=on"]
    if a.arch == "x86":
        args = ["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-vga", "std",
                "-boot", "order=d", "-cdrom", str(a.image)]
    else:
        args = ["qemu-system-aarch64", "-machine", "virt,gic-version=3,accel=tcg", "-cpu", "cortex-a72",
                "-kernel", str(a.image)]
    if a.firmware:
        args.extend(("-L", a.firmware))
    result = {"arch": a.arch, "memory_mib": a.memory, "iterations": a.iterations, "rounds": [], "ok": False}
    try:
        with (a.out / "serial.log").open("wb") as serial, (a.out / "qemu.log").open("wb") as qlog:
            with subprocess.Popen(args + common, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=qlog) as process:
                try:
                    g = Guest(process, serial)
                    g.expect(rb"\[KIRA FS\] KiraFS mounted", 0, 90)
                    g.expect(re.escape(PROMPT), 0)
                    g.command("ai observe")
                    g.memory_check()
                    for _ in range(4):
                        g.run_wasm()
                        g.run_wasm(nonzero=True)
                    baseline = g.settled()
                    result["baseline"] = dict(zip(FIELDS, baseline))
                    seen, nonzero_count = set(), 0
                    for i in range(0, a.iterations, 16):
                        block = []
                        for _ in range(min(16, a.iterations - i)):
                            pid, pages = g.run_wasm()
                            if pid in seen:
                                raise RuntimeError(f"repeated process result: {pid}")
                            seen.add(pid)
                            block.append(pages)
                        clean_pages = []
                        for _ in range(4):
                            pid, pages = g.run_wasm(nonzero=True)
                            if pid in seen:
                                raise RuntimeError(f"repeated process result: {pid}")
                            seen.add(pid)
                            nonzero_count += 1
                            clean_pages.append(pages)
                        state = g.settled(baseline)
                        result["rounds"].append({"completed": i + len(block), "pages_returned": block,
                                                 "nonzero_completed": nonzero_count,
                                                 "nonzero_pages_returned": clean_pages,
                                                 "memory": dict(zip(FIELDS, state))})
                    g.memory_check()
                    result["nonzero_iterations"] = nonzero_count
                    result["ok"] = True
                finally:
                    if process.poll() is None:
                        process.terminate()
                        try:
                            process.wait(10)
                        except subprocess.TimeoutExpired:
                            process.kill()
    except (OSError, RuntimeError) as error:
        result["error"] = str(error)
    finally:
        disk.unlink(missing_ok=True)
        (a.out / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"{a.arch}: " + (f"{a.iterations} successful and {result['nonzero_iterations']} nonzero memory lifecycle cycles passed" if result["ok"]
                           else result.get("error", "failed")))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--arch", choices=("x86", "arm64"), required=True)
    p.add_argument("--image", type=Path, required=True)
    p.add_argument("--disk", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--memory", type=int, default=128)
    p.add_argument("--iterations", type=int, default=32)
    p.add_argument("--firmware")
    args = p.parse_args()
    if not 1 <= args.iterations <= 256:
        p.error("--iterations must be between 1 and 256")
    raise SystemExit(run(args))
