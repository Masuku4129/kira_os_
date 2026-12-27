#!/usr/bin/env python3
"""Check paused QEMU ARM virt metadata only; requires QEMU >= 7.2 (FDT, pvpanic-pci) and cc."""
import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PROBE_ID = "kira-metadata-probe"
EXPECTED = (0, 3, 0, 0x0880, 0x1b36, 0x0011)


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_topology(topology, expected=EXPECTED):
    roots = topology
    require(len(roots) == 1 and roots[0]["bus"] == 0, f"unexpected PCI roots: {roots}")
    devices = roots[0]["devices"]
    probe = [d for d in devices if d.get("qdev_id") == PROBE_ID]
    other = [d for d in devices if d.get("qdev_id") != PROBE_ID]
    require(len(probe) == 1 and len(other) == 1, f"missing/ambiguous probe or extra devices: {devices}")
    bridge, d = other[0], probe[0]
    require((bridge["bus"], bridge["slot"], bridge["function"], bridge["class_info"]["class"])
            == (0, 0, 0, 0x0600), f"unexpected host bridge: {bridge}")
    identity = (d["bus"], d["slot"], d["function"], d["class_info"]["class"] if expected[3] is not None else None,
                d["id"]["vendor"], d["id"]["device"])
    require(identity == expected and "pci_bridge" not in d, f"unexpected test function: {d}")
    return (d["bus"] << 8) | (d["slot"] << 3) | d["function"]


def qemu_args(probe="pvpanic-pci"):
    return ["qemu-system-aarch64", "-no-user-config", "-nodefaults", "-S",
            "-machine", "virt,gic-version=3,iommu=smmuv3", "-accel", "tcg",
            "-cpu", "cortex-a72", "-m", "128", "-display", "none",
            "-monitor", "none", "-net", "none", "-qmp", "stdio",
            "-device", f"{probe},id={PROBE_ID},addr=03.0"]


def main():
    with tempfile.TemporaryDirectory(prefix="kira-arm-meta-") as work:
        dtb, check = Path(work) / "virt.dtb", Path(work) / "check"
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I.",
                        "tests/arm_smmu_metadata.c", "fdt.c", "-o", str(check)],
                       cwd=ROOT, timeout=30, check=True)
        commands = (
            ("qmp_capabilities", {}), ("query-status", {}), ("query-pci", {}),
            ("dumpdtb", {"filename": str(dtb)}), ("query-status", {}), ("quit", {}),
        )
        qmp = "".join(json.dumps({"execute": cmd, "arguments": args, "id": i}) + "\n"
                      for i, (cmd, args) in enumerate(commands))
        # No BIOS, guest binary, disk, host device, net device, display or resume.
        # The only added PCI function is the synthetic pvpanic notification device.
        result = subprocess.run(
            [*qemu_args(), "-serial", "none"],
            cwd=work, input=qmp, text=True, capture_output=True, timeout=30, check=False,
        )
        if result.returncode:
            raise RuntimeError(f"QEMU exited {result.returncode}: {result.stderr.strip()}\n{result.stdout.strip()}")
        replies = [json.loads(line) for line in result.stdout.splitlines() if line.strip()]
        greetings = [reply["QMP"] for reply in replies if "QMP" in reply]
        require(len(greetings) == 1, "missing or duplicate QMP greeting")
        for i, (cmd, _) in enumerate(commands[:-1]):
            matches = [reply for reply in replies if reply.get("id") == i]
            require(len(matches) == 1 and "return" in matches[0], f"{cmd}: {matches}")
        answers = {reply["id"]: reply["return"] for reply in replies if "id" in reply and "return" in reply}
        for i in (1, 4):
            require(answers[i].get("running") is False and answers[i].get("status") == "prelaunch",
                    f"CPU not in prelaunch: {answers[i]}")
        require(not any(reply.get("event") == "RESUME" for reply in replies), "unexpected RESUME event")
        rid = check_topology(answers[2])
        identity = EXPECTED
        print(f"QEMU {greetings[0]['version']['qemu']}: prelaunch before/after, "
              f"PCI identity {identity}, RID {rid:#x}", flush=True)
        subprocess.run([str(check), str(dtb), str(rid)], timeout=10, check=True)


if __name__ == "__main__":
    try:
        main()
    except (OSError, KeyError, TypeError, ValueError, RuntimeError, subprocess.SubprocessError) as err:
        raise SystemExit(f"ARM SMMU metadata: {err}") from err
