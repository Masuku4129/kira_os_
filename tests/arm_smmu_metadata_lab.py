#!/usr/bin/env python3
"""QEMU same-VM PCI/FDT metadata, SMMU fences and synthetic EDU DMA."""
import json
from pathlib import Path
import socket
import subprocess
import tempfile

from arm_smmu_metadata import ROOT, check_topology, qemu_args, require

TUPLE_PREFIX = "SMMU route tuple: "
MARKERS = (
    "SMMUv3 QEMU: deny-only stream entry publish and revoke acknowledged PASS",
    "SMMUv3 QEMU: 521 command acknowledgements and confirmed disable PASS",
    "SMMUv3 QEMU: EDU translated transfer, confinement and revoke PASS",
    "SMMUv3 QEMU: disabled queue stayed idle; restart preserved revoked entry PASS",
)


def receive(channel):
    line = channel.readline(65536)
    require(line and line.endswith(b"\n"), "missing/truncated QMP reply")
    return json.loads(line)


def command(channel, name, arguments=None, events=None):
    channel.write(json.dumps({"execute": name, "id": name, "arguments": arguments or {}}).encode() + b"\n")
    channel.flush()
    while True:
        reply = receive(channel)
        if "event" in reply:
            if events is not None:
                events.append(reply)
            continue
        require(reply.get("id") == name and "return" in reply, f"{name}: {reply}")
        return reply["return"]


def run_lab(work, lab, check):
    dtb = work / "virt.dtb"
    serial = work / "serial.log"
    err = work / "qemu.stderr"
    host, qemu = socket.socketpair()
    with host, qemu, err.open("wb") as error:
        args = [*qemu_args("edu,dma_mask=0xffffffffffffffff"), "-serial", f"file:{serial}", "-kernel", str(lab)]
        with subprocess.Popen(args, cwd=work, stdin=qemu, stdout=qemu, stderr=error) as proc:
            try:
                qemu.close()
                host.settimeout(20)
                with host.makefile("rwb") as channel:
                    require("QMP" in receive(channel), "missing QMP greeting")
                    events = []
                    command(channel, "qmp_capabilities", events=events)
                    before = command(channel, "query-status", events=events)
                    rid = check_topology(command(channel, "query-pci", events=events), (0, 3, 0, None, 0x1234, 0x11e8))
                    command(channel, "dumpdtb", {"filename": str(dtb)}, events)
                    after = command(channel, "query-status", events=events)
                    require(all(s.get("status") == "prelaunch" and s.get("running") is False
                                for s in (before, after)), "QEMU not in prelaunch")
                    require(not any(e["event"] == "RESUME" for e in events), "unexpected early resume")
                    meta = subprocess.check_output([str(check), str(dtb), str(rid)], timeout=5, text=True)
                    tuples = [s for s in meta.splitlines() if s.startswith(TUPLE_PREFIX)]
                    require(len(tuples) == 1, "missing or ambiguous host tuple")
                    print(f"QEMU prelaunch: PCI synthetic function 00:03.0; {meta.strip()}", flush=True)
                    events.clear()
                    command(channel, "cont", events=events)
                    while not any(e["event"] == "SHUTDOWN" for e in events):
                        events.append(receive(channel))
                    stops = [e.get("data", {}) for e in events if e.get("event") == "SHUTDOWN"]
                    require(len(stops) == 1 and stops[0].get("guest") is True
                            and stops[0].get("reason") == "guest-shutdown", f"unexpected stop: {stops}")
                require(proc.wait(timeout=5) == 0, "QEMU exited unsuccessfully")
            finally:
                if proc.poll() is None:
                    proc.kill()
    lines = serial.read_text().splitlines()
    expected = (*tuples, *MARKERS)
    require(not any("FAIL" in line for line in lines) and all(lines.count(s) == 1 for s in expected)
            and [s for s in lines if s in expected] == list(expected), f"unexpected lab serial log: {lines}")
    print("\n".join(lines))
    print("Same-VM ARM SMMU metadata, EDU DMA and revoke verified")


def main():
    with tempfile.TemporaryDirectory(prefix="kira-arm-meta-lab-") as directory:
        work = Path(directory)
        lab, check = work / "lab.elf", work / "check"
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I.",
                        "tests/arm_smmu_metadata.c", "fdt.c", "-o", str(check)],
                       cwd=ROOT, timeout=30, check=True)
        subprocess.run(["clang", "--target=aarch64-unknown-none-elf", "-ffreestanding", "-fno-builtin",
                        "-nostdlib", "-mgeneral-regs-only", "-mstrict-align", "-O2", "-Wall", "-Wextra",
                        "-Werror", "-I.", "-fuse-ld=lld", "-DKIRA_SMMU_METADATA_LAB", "-DKIRA_SMMU_DMA_LAB",
                        "-Wl,-T,tests/arm_smmu_vm.ld", "-o", str(lab), "tests/arm_smmu_vm_start.S",
                        "tests/arm_smmu_vm_test.c", "drivers/iommu/arm_smmu.c", "fdt.c",
                        "arch/aarch64/mem.S"],
                       cwd=ROOT, timeout=30, check=True)
        # QEMU places the bare ELF's DTB at RAM start only if load segments
        # leave room there (QEMU 8.2.2 hw/arm/boot.c, arm_load_elf caller).
        headers = subprocess.check_output(["readelf", "-Wl", str(lab)], timeout=5, text=True)
        loads = [int(line.split()[3], 16) for line in headers.splitlines() if line.strip().startswith("LOAD ")]
        require(loads and min(loads) == 0x40200000, f"unexpected ELF load addresses: {loads}")
        try:
            run_lab(work, lab, check)
        except Exception:
            for log in ("qemu.stderr", "serial.log"):
                path = work / log
                if path.exists():
                    print(f"{log}:\n{path.read_text(errors='replace')}")
            raise


if __name__ == "__main__":
    try:
        main()
    except (OSError, KeyError, TypeError, ValueError, subprocess.SubprocessError) as err:
        raise SystemExit(f"ARM SMMU metadata lab: {err}") from err
