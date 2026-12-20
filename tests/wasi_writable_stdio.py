#!/usr/bin/env python3
"""Emit a deterministic Preview1 module checking writable console descriptors."""
from pathlib import Path
import struct
import sys
from wasm_gen import I32, c32, ftype, name, section, uleb, vec

MESSAGE = b"wasi: writable stdio\n"


def module():
    def call(index, *args):
        return b"".join(map(c32, args)) + b"\x10" + uleb(index)

    def store(addr, value):
        return c32(addr) + c32(value) + b"\x36\x02\x00"

    def load(addr):
        return c32(addr) + b"\x28\x02\x00"

    def require_zero(expr, status):
        return expr + b"\x04\x40" + call(2, status) + b"\x0f\x0b"

    types = [ftype([I32, I32], [I32]), ftype([I32] * 4, [I32]),
             ftype([I32], []), ftype([], [])]
    imports = ("fd_fdstat_get", "fd_write", "proc_exit")
    code = b""
    for fd, addr in ((1, 0), (2, 24)):
        code += require_zero(call(0, fd, addr), 1)
        # Preview1 fdstat.fs_rights_base starts at +8; FD_WRITE is bit 6.
        code += require_zero(load(addr + 8) + c32(64) + b"\x71\x45", 2)
    code += store(64, 99) + require_zero(call(1, 1, 48, 2, 64), 3)
    # Preview1 allows a successful short write; the reference may consume
    # only the first ciovec. Finish the second ciovec, then verify the total.
    code += load(64) + c32(len(MESSAGE)) + b"\x47\x04\x40"
    code += require_zero(load(64) + c32(6) + b"\x47", 3)
    code += require_zero(call(1, 1, 56, 1, 64), 3)
    code += require_zero(load(64) + c32(len(MESSAGE) - 6) + b"\x47", 3)
    code += b"\x0b"
    body = b"\x00" + code + call(2, 0) + b"\x0b"
    data = struct.pack("<IIII", 80, 6, 86, len(MESSAGE) - 6) + bytes(16) + MESSAGE
    return (b"\0asm\1\0\0\0" + section(1, vec(types))
            + section(2, vec([name("wasi_snapshot_preview1") + name(n) + b"\x00" + uleb(t)
                              for n, t in zip(imports, (0, 1, 2))]))
            + section(3, b"\x01\x03") + section(5, b"\x01\x00\x01")
            + section(7, vec([name("_start") + b"\x00\x03", name("memory") + b"\x02\x00"]))
            + section(10, vec([uleb(len(body)) + body]))
            + section(11, vec([b"\x00" + c32(48) + b"\x0b" + uleb(len(data)) + data])))


if __name__ == "__main__":
    Path(sys.argv[1]).write_bytes(module())
