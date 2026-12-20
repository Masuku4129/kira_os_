#!/usr/bin/env python3
"""Emit a deterministic Preview1 module checking only nondecreasing WASI monotonic samples."""
from pathlib import Path
import struct
import sys
from wasm_gen import I32, I64, c32, c64, ftype, name, section, uleb, vec

MESSAGE = b"wasi: monotonic samples ordered\n"


def module():
    def call(index, *args):
        return b"".join(map(c32, args)) + b"\x10" + uleb(index)

    def require_zero(expr, status):
        return expr + b"\x04\x40" + call(2, status) + b"\x0f\x0b"

    def load64(addr):
        return c32(addr) + b"\x29\x03\x00"

    types = [ftype([I32, I64, I32], [I32]), ftype([I32] * 4, [I32]),
             ftype([I32], []), ftype([], [])]
    imports = ("clock_time_get", "fd_write", "proc_exit")
    code = b""
    # CLOCK_MONOTONIC is 1. Precision 1 is a hint, not a resolution check.
    for addr in (0, 8, 16):
        sample = c32(1) + c64(1) + c32(addr) + b"\x10\x00"
        code += require_zero(sample, 1)
    for older, newer in ((0, 8), (8, 16)):
        # WASI timestamp is unsigned u64. Equal samples are valid.
        code += require_zero(load64(older) + load64(newer) + b"\x56", 2)  # i64.gt_u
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
