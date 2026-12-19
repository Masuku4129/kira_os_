#!/usr/bin/env python3
"""Bind a KIRA image bundle to the exact source checkout and image bytes."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import sys

PROFILES = {
    "x86-qemu": ("kira.iso", "kira.disk", "kira.bin", "kira-bios.img", "kira-grub.iso"),
    "x86-upgrade": ("kira.iso", "kira_disk.img"),
    "arm64-qemu": ("kira-arm64.img", "kira-arm64.disk"),
}
COMMIT = re.compile(r"[0-9a-f]{40}")


def image_info(path: Path) -> dict:
    digest = hashlib.sha256()
    size = 0
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            digest.update(chunk)
            size += len(chunk)
    if not size:
        raise ValueError(f"{path.name}: empty artifact")
    return {"size_bytes": size, "sha256": digest.hexdigest()}


def run(args) -> None:
    manifest = args.root / (args.profile + "-manifest.json")
    if args.commit is not None and not COMMIT.fullmatch(args.commit):
        raise ValueError("source commit must be a full lowercase Git SHA")
    names = PROFILES[args.profile]
    if args.mode == "create":
        if args.commit is None:
            raise ValueError("source commit is required to create a manifest")
        record = {"schema": 1, "profile": args.profile, "source_commit": args.commit,
                  "files": {name: image_info(args.root / name) for name in names}}
        manifest.write_text(json.dumps(record, sort_keys=True, indent=2) + "\n", encoding="utf-8")
        print(f"{args.profile}: recorded images built from {args.commit}")
        return
    record = json.loads(manifest.read_text(encoding="utf-8"))
    if not isinstance(record, dict) or type(record.get("schema")) is not int or record["schema"] != 1:
        raise ValueError("unknown build manifest schema")
    if record.get("profile") != args.profile:
        raise ValueError("manifest profile does not match bundle profile")
    actual_commit = record.get("source_commit")
    if not isinstance(actual_commit, str) or not COMMIT.fullmatch(actual_commit):
        raise ValueError("invalid source commit in manifest")
    if args.commit and actual_commit != args.commit:
        raise ValueError(f"source commit mismatch: manifest {actual_commit}, expected {args.commit}")
    expected = record.get("files")
    if not isinstance(expected, dict) or set(expected) != set(names):
        raise ValueError("manifest file set does not match bundle profile")
    for name in names:
        if expected[name] != image_info(args.root / name):
            raise ValueError(f"{name}: image bytes or size do not match manifest")
    print(f"{args.profile}: images match manifest ({actual_commit})")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("create", "verify"))
    parser.add_argument("--root", type=Path, default=Path("."))
    parser.add_argument("--profile", choices=PROFILES, required=True)
    parser.add_argument("--commit")
    args = parser.parse_args()
    try:
        run(args)
    except (OSError, ValueError) as error:
        print(f"build manifest: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
