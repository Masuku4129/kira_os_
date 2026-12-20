#!/usr/bin/env python3
"""Emit a deterministic Preview1 module checking stdout close and fresh stdio across launches."""
from pathlib import Path
import struct
import sys
from wasm_gen import I32, c32, ftype, name, section, uleb, vec

STDOUT = b"wasi: stdout ready\n"
STDERR = b"wasi: stderr ready\n"


def module():
    def call(index, *args):
        return b"".join(map(c32, args)) + b"\x10" + uleb(index)

    def store(addr, value):
        return c32(addr) + c32(value) + b"\x36\x02\x00"

    def load(addr):
        return c32(addr) + b"\x28\x02\x00"

    def require_zero(expr, status):
        return expr + b"\x04\x40" + call(2, status) + b"\x0f\x0b"

    def write(fd, iov, expected, status):
        return (store(16, 99) + require_zero(call(0, fd, iov, 1, 16), status)
                + require_zero(load(16) + c32(len(expected)) + b"\x47", status))

    types = [ftype([I32] * 4, [I32]), ftype([I32], [I32]),
             ftype([I32], []), ftype([], [])]
    imports = ("fd_write", "fd_close", "proc_exit")
    code = write(1, 0, STDOUT, 1)
    code += require_zero(call(1, 1), 2)
    code += write(2, 8, STDERR, 3)
    body = b"\x00" + code + call(2, 0) + b"\x0b"

    # Two ciovecs at offsets 0/8, then a count slot and immutable message bytes.
    data = struct.pack("<IIIII", 20, len(STDOUT), 20 + len(STDOUT), len(STDERR), 0)
    data += STDOUT + STDERR
    return (b"\0asm\1\0\0\0" + section(1, vec(types))
            + section(2, vec([name("wasi_snapshot_preview1") + name(n) + b"\x00" + uleb(t)
                              for n, t in zip(imports, (0, 1, 2))]))
            + section(3, b"\x01\x03") + section(5, b"\x01\x00\x01")
            + section(7, vec([name("_start") + b"\x00\x03", name("memory") + b"\x02\x00"]))
            + section(10, vec([uleb(len(body)) + body]))
            + section(11, vec([b"\x00" + c32(0) + b"\x0b" + uleb(len(data)) + data])))



if __name__ == "__main__":
    Path(sys.argv[1]).write_bytes(module())
