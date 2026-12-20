#!/usr/bin/env python3
"""Verify the frozen KIRA ARM64 GitHub artifact before staging any member."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import zipfile

ARTIFACT_ID = 17370643190
RUN_ID = 50638076289
SOURCE = "160a7d67d82ddb842a3abd6619ce14b12307ff93"
ZIP_SIZE = 1728878
ZIP_SHA = "5c758399c226d084f3ee9f9d56ab74f0e4179388e9afbaca12c6f0acb693579a"
FILES = {
    "kira-arm64.img": (872780, "f6dd12096e98cdf5a9c67634ab9b42bd47bdc402e0f36139c5136a3842d8c5c9"),
    "kira-arm64.disk": (16777216, "40ffc7fc87a8bb5b5f1353b0f4586b71f802200c8362a301cf8114f132380117"),
    "arm64-qemu-manifest.json": (412, "92f9f16f33a0ebb11bf21b6308fdcaceb132c7df2496210a67664ab8f63f0055"),
}


def verify(path):
    if path.stat().st_size != ZIP_SIZE:
        raise ValueError("unexpected GitHub archive size")
    raw = path.read_bytes()
    if len(raw) != ZIP_SIZE or hashlib.sha256(raw).hexdigest() != ZIP_SHA:
        raise ValueError("unexpected GitHub archive digest")
    with zipfile.ZipFile(io.BytesIO(raw)) as archive:
        members = archive.infolist()
        if len(members) != len(FILES) or {i.filename for i in members} != set(FILES):
            raise ValueError("unexpected artifact members")
        result = {}
        for member in members:
            size, digest = FILES[member.filename]
            if member.file_size != size:
                raise ValueError(f"{member.filename}: unexpected size")
            data = archive.read(member)
            if len(data) != size or hashlib.sha256(data).hexdigest() != digest:
                raise ValueError(f"{member.filename}: unexpected digest")
            result[member.filename] = data
    record = json.loads(result["arm64-qemu-manifest.json"])
    expected = {name: {"size_bytes": size, "sha256": digest}
                for name, (size, digest) in FILES.items() if not name.endswith(".json")}
    if record != {"schema": 1, "profile": "arm64-qemu", "source_commit": SOURCE, "files": expected}:
        raise ValueError("unexpected GitHub artifact manifest")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--out", type=Path, help="optionally stage into a new directory")
    args = parser.parse_args()
    try:
        files = verify(args.archive)
        if args.out:
            # Caller declares a new disposable directory; never replace any prior inputs.
            args.out.mkdir()
            for name, data in files.items():
                with (args.out / name).open("xb") as target:
                    target.write(data)
    except (OSError, ValueError, zipfile.BadZipFile) as exc:
        parser.exit(1, f"Forge guest: {exc}\n")
    print(f"Forge guest: verified run {RUN_ID}, artifact {ARTIFACT_ID}, source {SOURCE}")


if __name__ == "__main__":
    main()
