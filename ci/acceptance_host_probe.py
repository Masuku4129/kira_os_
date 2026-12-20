"""Build and run one existing acceptance fixture in its own temporary directory."""
import argparse
from pathlib import Path
import subprocess
import tempfile

PROBES = {
    "wasi-empty": ["-O2", "-w", "-I.", "tests/wasm_host.c", "-lm"],
    "wasi-writable": ["-O2", "-w", "-I.", "tests/wasm_host.c", "-lm"],
    "wasi-fresh": ["-O2", "-w", "-I.", "tests/wasm_host.c", "-lm"],
    "wasi-monotonic": ["-O2", "-w", "-I.", "tests/wasm_host.c", "-lm"],
    "wasi-seek": ["-O2", "-w", "-I.", "tests/wasm_host.c", "-lm"],
    "kvr-snapshot": [
        "-std=c11",
        "-O1",
        "-g",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-I.",
        "-fsanitize=address,undefined",
        "tests/kvr_data_snapshot_test.c"
    ],
    "dma-kdrv-release": [
        "-O1",
        "-g",
        "-Wall",
        "-Werror",
        "-DKIRA_HOST_TEST",
        "-I.",
        "-Iarch/x86_64",
        "-no-pie",
        "-ffunction-sections",
        "-fdata-sections",
        "-Wl,--gc-sections",
        "-fsanitize=undefined",
        "tests/kdrv_release_test.c"
    ],
    "smmu-controller-model": [
        "-O1",
        "-g",
        "-Wall",
        "-Werror",
        "-DKIRA_HOST_TEST",
        "-I.",
        "-Iarch/x86_64",
        "-no-pie",
        "-fsanitize=address,undefined",
        "tests/arm_smmu_prepare_test.c",
        "drivers/iommu/arm_smmu.c"
    ]
}

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("case", choices=PROBES)
    case = parser.parse_args().case
    with tempfile.TemporaryDirectory(prefix="kira-probe-") as work:
        exe = Path(work) / case
        build = subprocess.run(["gcc", *PROBES[case], "-o", str(exe)], check=False)
        if build.returncode:
            return build.returncode
        if case in ("wasi-empty", "wasi-writable", "wasi-fresh", "wasi-monotonic", "wasi-seek"):
            return subprocess.run([
                "python3", "ci/wasi_empty_check.py", "host", "--runner", str(exe),
                "--fixture", case.removeprefix("wasi-"), "--out", f"{case}-ci-out/host"
            ], check=False).returncode
        return subprocess.run([str(exe)], check=False).returncode

if __name__ == "__main__":
    raise SystemExit(main())
