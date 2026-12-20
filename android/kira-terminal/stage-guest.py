#!/usr/bin/env python3
"""Stage a proven combined ARM64 KIRA image; never synthesize either guest app."""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile

NAMES_AND_LIMITS = {"kira-arm64.img": 16 << 20, "kira-arm64.disk": 256 << 20,
                    "arm64-qemu-manifest.json": 8192}
APPS = ("/bin/forge", "/data/kcc/dozor")
BUILD_MANIFEST = Path(__file__).resolve().parents[2] / "ci" / "build_manifest.py"


def verify(root, commit):
    for name, limit in NAMES_AND_LIMITS.items():
        path = root / name
        info = path.lstat()
        if not stat.S_ISREG(info.st_mode) or not 0 < info.st_size <= limit:
            raise ValueError(f"{name}: expected bounded regular file")
    subprocess.run([sys.executable, str(BUILD_MANIFEST), "verify", "--profile", "arm64-qemu",
                    "--commit", commit, "--root", str(root)], check=True, timeout=30)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--commit", required=True, help="exact tested combined guest commit")
    parser.add_argument("--kfstool", type=Path, required=True, help="trusted host reader from KIRA source")
    parser.add_argument("--forge-sha256", required=True)
    parser.add_argument("--dozor-sha256", required=True)
    parser.add_argument("--out", type=Path, required=True, help="new guest staging directory")
    args = parser.parse_args()
    expected = (args.forge_sha256, args.dozor_sha256)
    if not re.fullmatch(r"[0-9a-f]{40}", args.commit) or any(
            not re.fullmatch(r"[0-9a-f]{64}", digest) for digest in expected):
        parser.error("require full commit and two full app digests")
    try:
        verify(args.root, args.commit)
        with tempfile.TemporaryDirectory() as temp:
            checked = Path(temp)
            for name in NAMES_AND_LIMITS:
                shutil.copyfile(args.root / name, checked / name)
            disk = checked / "kira-arm64.disk"
            for name, digest in zip(APPS, expected):
                with tempfile.TemporaryFile() as output:
                    subprocess.run([str(args.kfstool.resolve()), str(disk), "cat", name],
                                   stdout=output, check=True, timeout=15)
                    length = output.tell()
                    if not 64 <= length <= 8 << 20:
                        raise ValueError(f"{name}: unexpected application size")
                    output.seek(0)
                    data = output.read()
                    if (data[:6] != b"\x7fELF\x02\x01" or data[18:20] != b"\xb7\x00"
                            or hashlib.sha256(data).hexdigest() != digest):
                        raise ValueError(f"{name}: expected the exact verified AArch64 application")
            # The reader must not have modified any verified input.
            verify(checked, args.commit)
            args.out.mkdir()
            for name in NAMES_AND_LIMITS:
                with (checked / name).open("rb") as source, (args.out / name).open("xb") as target:
                    shutil.copyfileobj(source, target)
            verify(args.out, args.commit)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(1, f"KIRA guest staging refused: {error}\n")
    print("Verified separate Forge + Dozor binaries in the exact ARM64 KIRA disk")


if __name__ == "__main__":
    main()
