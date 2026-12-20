#!/usr/bin/env python3
"""Build a combined ARM64 KIRA seed from explicitly pinned, CI-produced inputs."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile

import build_manifest

FORGE_COMMIT = "14ab6f617663d810cd6540194f8a55be02adb00a"
FORGE_HEAD = "73a64d91038b0081c2db17ecc791acdd3c897fb9"
FORGE_RUN = 50649168243
FORGE_ARTIFACT = 17375089130
FORGE_ZIP_SHA = "33d87eb93e03f657659f9560a54bc4285a3b32b4d534507a5882f141fcc09ee7"
DOZOR_COMMIT = "f3bd4e0aa66a19378c16629722448c445feef24e"
DOZOR_RUN = 50646459658
DOZOR_ARTIFACT = 17374048249
DOZOR_SIZE = 9136
DOZOR_SHA = "906ab52426d6b1b63567fd7934b4a51d29bfb7fe3768af4bad24ee521d1d589f"
APPS = ("/bin/forge", "/data/kcc/dozor")
FILES = {"kira-arm64.img": 16 << 20, "kira-arm64.disk": 256 << 20,
         "arm64-qemu-manifest.json": 8192}


def bounded(path, limit):
    attrs = path.lstat()
    if not stat.S_ISREG(attrs.st_mode) or not 0 < attrs.st_size <= limit:
        raise ValueError(f"{path.name}: expected a bounded regular file")
    return build_manifest.image_info(path)


def elf(data):
    if (not 64 <= len(data) <= 8 << 20 or data[:6] != b"\x7fELF\x02\x01"
            or data[18:20] != b"\xb7\x00"):
        raise ValueError("not a bounded AArch64 ELF")
    return {"size_bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}


def kfs(tool, disk, *args, **kwargs):
    return subprocess.run([str(tool), str(disk)] + list(args), check=True, timeout=30, **kwargs)


def inspect_app(tool, disk, guest_path):
    disk_info = bounded(disk, FILES["kira-arm64.disk"])
    with tempfile.TemporaryFile() as output:
        kfs(tool, disk, "cat", guest_path, stdout=output)
        if not 64 <= output.tell() <= 8 << 20:
            raise ValueError(f"{guest_path}: invalid extracted ELF size")
        output.seek(0)
        data = output.read()
    if bounded(disk, FILES["kira-arm64.disk"]) != disk_info:
        raise ValueError("kfstool changed disk during readback")
    return elf(data)


def manifest(root, mode, commit):
    build_manifest.run(argparse.Namespace(root=root, mode=mode, commit=commit, profile="arm64-qemu"))


def run(args):
    tool = args.kfstool.resolve(strict=True)
    seed = args.forge_seed.resolve(strict=True)
    dozor = args.dozor.absolute()
    out = args.out.absolute()
    if out.exists() or out.is_symlink():
        raise ValueError("output must be a new directory")
    for name, limit in FILES.items():
        bounded(seed / name, limit)
    manifest(seed, "verify", FORGE_COMMIT)
    if bounded(dozor, DOZOR_SIZE) != {"size_bytes": DOZOR_SIZE, "sha256": DOZOR_SHA}:
        raise ValueError("Dozor SHA-256 or size differs from tested ELF")
    dozor_info = elf(dozor.read_bytes())

    with tempfile.TemporaryDirectory(prefix="kira-combined-", dir=out.parent) as temp:
        stage = Path(temp)
        for name in ("kira-arm64.img", "kira-arm64.disk"):
            shutil.copyfile(seed / name, stage / name)
        disk = stage / "kira-arm64.disk"
        forge_info = inspect_app(tool, disk, APPS[0])
        kfs(tool, disk, "put", APPS[1], str(dozor))
        if inspect_app(tool, disk, APPS[0]) != forge_info:
            raise ValueError("installing Dozor changed Forge bytes")
        if inspect_app(tool, disk, APPS[1]) != dozor_info:
            raise ValueError("Dozor readback differs from tested ELF")
        manifest(seed, "verify", FORGE_COMMIT)
        manifest(stage, "create", args.commit)
        manifest(stage, "verify", args.commit)
        meta = {"schema": 1, "combined_commit": args.commit, "arch": "arm64",
                "forge_seed": {"source_commit": FORGE_COMMIT, "pull_request_head": FORGE_HEAD,
                               "run_id": FORGE_RUN,
                               "artifact_id": args.forge_artifact, "zip_sha256": args.forge_zip_sha256},
                "dozor_input": {"source_commit": DOZOR_COMMIT, "run_id": DOZOR_RUN,
                                "artifact_id": DOZOR_ARTIFACT},
                "files": {name: bounded(stage / name, limit) for name, limit in FILES.items()},
                "guest_files": dict(zip(APPS, (forge_info, dozor_info)))}
        (stage / "guest-provenance.json").write_text(json.dumps(meta, indent=2, sort_keys=True) + "\n",
                                                     encoding="utf-8")
        stage.rename(out)
    manifest(out, "verify", args.commit)
    print(f"Combined guest created in {out}: Forge {forge_info['sha256']}, Dozor {DOZOR_SHA}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("forge-seed", "dozor", "kfstool", "out"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--forge-artifact", required=True, type=int)
    parser.add_argument("--forge-zip-sha256", required=True)
    args = parser.parse_args()
    if (not re.fullmatch(r"[a-f0-9]{40}", args.commit) or args.forge_artifact != FORGE_ARTIFACT
            or args.forge_zip_sha256 != FORGE_ZIP_SHA):
        parser.error("require exact commit and Forge artifact identity")
    try:
        run(args)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Combined guest creation refused: {error}\n")


if __name__ == "__main__":
    main()
