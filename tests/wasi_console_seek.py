#!/usr/bin/env python3
"""Emit a deterministic Preview1 module checking KIRA non-seekable console writability."""
from pathlib import Path
import struct
import sys
from wasm_gen import I32, I64, c32, c64, ftype, name, section, uleb, vec

MESSAGE = b"wasi: console remains writable\n"


def module():
    def call(index, *args):
        return b"".join(map(c32, args)) + b"\x10" + uleb(index)

    def require_zero(expr, status):
        return expr + b"\x04\x40" + call(2, status) + b"\x0f\x0b"

    types = [ftype([I32, I64, I32, I32], [I32]), ftype([I32] * 4, [I32]),
             ftype([I32], []), ftype([], [])]
    imports = ("fd_seek", "fd_write", "proc_exit")
    # Ordinary SEEK_SET to offset 0 on open stdout. KIRA requires SPIPE.
    seek = c32(1) + c64(0) + c32(0) + c32(0) + b"\x10\x00"
    code = require_zero(seek + c32(70) + b"\x47", 1)
    code += require_zero(call(1, 1, 24, 1, 32), 3)
    written = c32(32) + b"\x28\x02\x00"
    code += require_zero(written + c32(len(MESSAGE)) + b"\x47", 3)
    body = b"\x00" + code + call(2, 0) + b"\x0b"

    data = struct.pack("<III", 36, len(MESSAGE), 99) + MESSAGE
    return (b"\0asm\1\0\0\0" + section(1, vec(types))
            + section(2, vec([name("wasi_snapshot_preview1") + name(n) + b"\x00" + uleb(t)
                              for n, t in zip(imports, (0, 1, 2))]))
            + section(3, b"\x01\x03") + section(5, b"\x01\x00\x01")
            + section(7, vec([name("_start") + b"\x00\x03", name("memory") + b"\x02\x00"]))
            + section(10, vec([uleb(len(body)) + body]))
            + section(11, vec([b"\x00" + c32(24) + b"\x0b" + uleb(len(data)) + data])))



if __name__ == "__main__":
    Path(sys.argv[1]).write_bytes(module())
