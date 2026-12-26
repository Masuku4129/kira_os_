#!/usr/bin/env python3
"""KVR acceptance: overlap two ordinary instances on a private copied disk."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess

from memory_vm import EXIT, FIELDS, Guest, PROMPT

ROOT = Path(__file__).resolve().parents[1]
SPAWN = rb"\[KIRA PROC\] pid (\d+) 'wasm' started from ELF:"
BEGIN = rb"kvr: begin=([0-9a-f]{16})"
DONE = rb"kvr: done=([0-9a-f]{16}) state=([0-9a-f]{16})"
SALT = 0xD1B54A32D192ED03
STEP = 0x9E3779B97F4A7C15
MASK = (1 << 64) - 1
MODULE = "/wasm/kvrtwin.wasm"
EXIT_MODULE = "/wasm/kvrexit.wasm"
CANCEL_MODULE = "/wasm/kvrcancel.wasm"
INTENT = rb"kvr: self-exit=([0-9a-f]{16}) code=7"


def build(out, name="kvrtwin", *, self_exit=False, cancel_wait=False):
    obj = out / (name + ".o")
    wasm = out / (name + ".wasm")
    flags = ["-DKVR_SELF_EXIT"] if self_exit else []
    if cancel_wait:
        flags.append("-DKVR_CANCEL_WAIT")
    subprocess.run(["clang", "--target=wasm32", "-O2", "-ffreestanding", "-fno-builtin",
                    *flags, "-I", ROOT / "userland/wasm", "-c",
                    ROOT / "tests/kvr_instances.c", "-o", obj], check=True)
    subprocess.run(["wasm-ld", "--no-entry", "--export=kmain", "-z", "stack-size=65536",
                    "--initial-memory=131072", obj, "-o", wasm], check=True)
    obj.unlink()
    return wasm


def exercise(g, result):
    g.expect(rb"\[KIRA FS\] KiraFS mounted", 0, 90)
    g.expect(re.escape(PROMPT), 0)
    g.command("ai observe")

    # Warm the same interpreter/JIT, output, and module paths before baselining.
    warm = g.command("wasm " + MODULE)
    g.expect(DONE, warm, 60)
    g.expect(EXIT, warm, 60)
    baseline = g.settled()
    result["baseline"] = dict(zip(FIELDS, baseline))

    first = g.command("wasm " + MODULE)
    g.expect(SPAWN, first)
    a = g.expect(BEGIN, first)
    second = g.command("wasm " + MODULE)
    g.expect(SPAWN, second)
    b = g.expect(BEGIN, second)
    if a[1] == b[1]:
        raise RuntimeError("instance seeds must differ")
    second_ready = second + b.end()
    if re.search(DONE + b"|" + EXIT, g.data[first:second_ready]):
        raise RuntimeError("the first instance completed before the second began")

    # Wait independently for both expected mutations and both matching exits.
    for seed in (a[1], b[1]):
        expected = (((int(seed, 16) ^ SALT) + STEP) & MASK)
        g.expect(rb"kvr: done=" + seed + b" state=" + f"{expected:016x}".encode(), second_ready)
    completed = set()
    for entry in re.finditer(SPAWN, g.data[first:second_ready]):
        completed.add(int(entry[1]))
    if len(completed) != 2:
        raise RuntimeError(f"wanted two distinct start PIDs, got {completed}")
    result["seeds"] = [a[1].decode(), b[1].decode()]
    result["pages_returned"] = {}
    for pid in sorted(completed):
        pattern = EXIT.replace(rb"(\d+)", str(pid).encode(), 1)
        pages = int(g.expect(pattern, second_ready, 60)[1])
        result["pages_returned"][pid] = pages
    result["after"] = dict(zip(FIELDS, g.settled(baseline)))



def cleanup_pattern(pid, code):
    return EXIT.replace(rb"(\d+)", str(pid).encode(), 1).replace(
        b"exit code 0", f"exit code {code}".encode(), 1)


def launch(g, path):
    start = g.command("wasm " + path)
    pid = int(g.expect(SPAWN, start)[1])
    seed = g.expect(BEGIN, start)[1]
    return start, pid, seed


def expected_done(seed):
    value = (((int(seed, 16) ^ SALT) + STEP) & MASK)
    return rb"kvr: done=" + seed + b" state=" + f"{value:016x}".encode()



def warm_stack_peak(g, result):
    before = g.settled()
    starts = [launch(g, MODULE) for _ in range(3)]
    pids = {pid for _, pid, _ in starts}
    if len(pids) != 3:
        raise RuntimeError("expected three distinct warm-up PIDs")
    last_start, _, _ = starts[-1]
    peak = last_start + g.expect(BEGIN, last_start).end()
    if re.search(DONE + b"|" + EXIT, g.data[starts[0][0]:peak]):
        raise RuntimeError("warm-up did not reach three concurrent kernel stacks")
    returned = {}
    for _, pid, seed in starts:
        g.expect(expected_done(seed), peak)
        returned[pid] = int(g.expect(cleanup_pattern(pid, 0), peak)[1])
    after = g.settled()
    result["self_exit_stack_warmup"] = {
        "before": dict(zip(FIELDS, before)),
        "after": dict(zip(FIELDS, after)),
        "pages_returned": returned,
    }
    # Both architectures recycle mapped 16 KiB kernel stacks by slot. Two
    # already overlapped above; reaching the third can reserve one more.
    if after[1:] != before[1:] or before[0] - after[0] not in (0, 16):
        raise RuntimeError(f"unexpected stack-pool warm-up delta: {before} -> {after}")
    return after


def exercise_self_exit(g, result):
    warm, warm_pid, seed = launch(g, EXIT_MODULE)
    if g.expect(INTENT, warm)[1] != seed:
        raise RuntimeError("self-exit warm-up seed mismatch")
    g.expect(cleanup_pattern(warm_pid, 7), warm)
    baseline = warm_stack_peak(g, result)

    early, early_pid, early_seed = launch(g, EXIT_MODULE)
    peer, peer_pid, peer_seed = launch(g, MODULE)
    peer_ready = peer + g.expect(BEGIN, peer).end()
    early_pattern = cleanup_pattern(early_pid, 7)
    if re.search(early_pattern, g.data[early:peer_ready]):
        raise RuntimeError("the early process exited before its peer started")
    intent = g.expect(INTENT, peer_ready)
    if intent[1] != early_seed:
        raise RuntimeError("self-exit seed mismatch")
    early_done = g.expect(early_pattern, peer_ready + intent.end())
    released_at = peer_ready + intent.end() + early_done.end()
    if re.search(expected_done(peer_seed), g.data[peer_ready:released_at]):
        raise RuntimeError("peer completed before early process released its pages")

    again, again_pid, again_seed = launch(g, MODULE)
    again_ready = again + g.expect(BEGIN, again).end()
    if re.search(expected_done(peer_seed), g.data[released_at:again_ready]):
        raise RuntimeError("peer completed before the subsequent instance began")
    if len({early_pid, peer_pid, again_pid}) != 3 or len({early_seed, peer_seed, again_seed}) != 3:
        raise RuntimeError("expected three distinct PIDs and seeds")
    g.expect(expected_done(peer_seed), again_ready)
    g.expect(expected_done(again_seed), again_ready)
    peer_pages = int(g.expect(cleanup_pattern(peer_pid, 0), again_ready)[1])
    again_pages = int(g.expect(cleanup_pattern(again_pid, 0), again_ready)[1])
    result["self_exit"] = {
        "baseline": dict(zip(FIELDS, baseline)),
        "early": {"pid": early_pid, "code": 7, "pages": int(early_done[1])},
        "peer": {"pid": peer_pid, "code": 0, "pages": peer_pages},
        "subsequent": {"pid": again_pid, "code": 0, "pages": again_pages},
    }
    result["self_exit"]["after"] = dict(zip(FIELDS, g.settled(baseline)))


def cancel_round(g):
    target, target_pid, _ = launch(g, CANCEL_MODULE)
    peer, peer_pid, peer_seed = launch(g, MODULE)
    if target_pid == peer_pid:
        raise RuntimeError("expected separate cancellation target and peer")
    requested = g.command(f"wasm-cancel {target_pid}")
    g.expect(rb"wasm-cancel: requested", requested)
    if re.search(expected_done(peer_seed), g.data[peer:requested]):
        raise RuntimeError("peer finished before the cancellation request")
    cancelled = int(g.expect(cleanup_pattern(target_pid, 130), target)[1])
    g.expect(expected_done(peer_seed), peer)
    survived = int(g.expect(cleanup_pattern(peer_pid, 0), peer)[1])
    refused = g.command(f"wasm-cancel {target_pid}")
    g.expect(rb"wasm-cancel: no active WASM instance with this PID", refused)
    again, again_pid, again_seed = launch(g, MODULE)
    g.expect(expected_done(again_seed), again)
    restarted = int(g.expect(cleanup_pattern(again_pid, 0), again)[1])
    return {
        "target": {"pid": target_pid, "code": 130, "pages": cancelled},
        "peer": {"pid": peer_pid, "code": 0, "pages": survived},
        "subsequent": {"pid": again_pid, "code": 0, "pages": restarted},
    }


def exercise_cancel(g, result):
    before = g.settled()
    warm = cancel_round(g)
    baseline = g.settled()
    # The kernel heap keeps one empty slab per size class. The first
    # cancellation can populate one previously unused class (one 4 KiB page).
    slab_delta = baseline[3] - before[3]
    if (slab_delta not in (0, 1) or before[0] - baseline[0] != 4 * slab_delta
            or baseline[1:3] != before[1:3] or baseline[4:] != before[4:]):
        raise RuntimeError(f"unexpected cancellation warm-up delta: {before} -> {baseline}")
    evidence = {"before": dict(zip(FIELDS, before)), "warm": warm,
                "baseline": dict(zip(FIELDS, baseline)), "rounds": []}
    result["forced_cancel"] = evidence
    for _ in range(3):
        case = cancel_round(g)
        case["after"] = dict(zip(FIELDS, g.settled(baseline)))
        evidence["rounds"].append(case)


def run(a):
    a.out.mkdir(parents=True, exist_ok=True)
    disk = a.out / "work.disk"
    result = {"arch": a.arch, "ok": False}
    try:
        wasm = build(a.out)
        result["module_sha256"] = hashlib.sha256(wasm.read_bytes()).hexdigest()
        exit_wasm = build(a.out, "kvrexit", self_exit=True)
        result["self_exit_module_sha256"] = hashlib.sha256(exit_wasm.read_bytes()).hexdigest()
        cancel_wasm = build(a.out, "kvrcancel", cancel_wait=True)
        result["cancel_module_sha256"] = hashlib.sha256(cancel_wasm.read_bytes()).hexdigest()
        shutil.copyfile(a.disk, disk)
        subprocess.run([a.kfstool, disk, "put", MODULE, wasm], check=True)
        subprocess.run([a.kfstool, disk, "put", EXIT_MODULE, exit_wasm], check=True)
        subprocess.run([a.kfstool, disk, "put", CANCEL_MODULE, cancel_wasm], check=True)
        args = (["qemu-system-x86_64", "-machine", "q35,accel=tcg", "-vga", "std",
                 "-boot", "order=d", "-cdrom", str(a.image)] if a.arch == "x86" else
                ["qemu-system-aarch64", "-machine", "virt,gic-version=3,accel=tcg",
                 "-cpu", "cortex-a72", "-kernel", str(a.image)])
        common = ["-m", "128", "-smp", "2", "-display", "none", "-monitor", "none",
                  "-serial", "stdio", "-nic", "none",
                  "-drive", f"file={disk},id=data,format=raw,if=none",
                  "-device", "virtio-blk-pci,drive=data,disable-legacy=on"]
        with (a.out / "serial.log").open("wb") as serial, (a.out / "qemu.log").open("wb") as qlog:
            with subprocess.Popen(args + common, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=qlog) as process:
                try:
                    guest = Guest(process, serial)
                    exercise(guest, result)
                    exercise_self_exit(guest, result)
                    exercise_cancel(guest, result)
                    result["ok"] = True
                finally:
                    if process.poll() is None:
                        process.terminate()
                        try:
                            process.wait(10)
                        except subprocess.TimeoutExpired:
                            process.kill()
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        result["error"] = str(error)
    finally:
        disk.unlink(missing_ok=True)
        (a.out / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"{a.arch} KVR concurrent instances: " + json.dumps(result))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--arch", choices=("x86", "arm64"), required=True)
    p.add_argument("--image", type=Path, required=True)
    p.add_argument("--disk", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--kfstool", type=Path, default=ROOT / "tools/kfstool")
    raise SystemExit(run(p.parse_args()))
