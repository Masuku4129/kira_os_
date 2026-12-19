#!/usr/bin/env python3
"""Install the pinned Spatial 01 KWP1 asset in a KiraFS image, using only Python stdlib."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

root = Path(__file__).resolve().parents[1]
want = 12 + 640 * 360 * 3

def unpack(source):
    stream = zlib.decompressobj()
    raw = stream.decompress(source.read_bytes(), want + 1)
    if len(raw) != want or not stream.eof or stream.unused_data or stream.unconsumed_tail:
        raise ValueError("Spatial 01 wallpaper size or compression mismatch")
    if struct.unpack_from("<4sII", raw) != (b"KWP1", 640, 360):
        raise ValueError("Spatial 01 wallpaper header mismatch")
    return raw

def main(args):
    asset = root / "data/spatial-01.kwp.zlib"
    raw = unpack(asset)
    if len(args) == 2 and args[0] == "--extract":
        Path(args[1]).write_bytes(raw)
        return
    if len(args) != 1:
        raise SystemExit("usage: put_spatial_wallpaper.py DISK | --extract FILE")
    with tempfile.TemporaryDirectory() as work:
        image = Path(work) / "wallpaper.kwp"
        image.write_bytes(raw)
        subprocess.run([root / "tools/kfstool", args[0], "put", "/etc/wallpaper.kwp", image], check=True)

if __name__ == "__main__":
    main(sys.argv[1:])
