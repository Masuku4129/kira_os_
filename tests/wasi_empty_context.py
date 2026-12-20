#!/usr/bin/env python3
"""Emit a deterministic Preview1 module exercising a genuinely empty context."""
from pathlib import Path
import struct
import sys
from wasm_gen import I32, c32, ftype, name, section, uleb, vec

MESSAGE = b"wasi: empty argv and environ\n"


def module():
    def call(index, *args):
        return b"".join(map(c32, args)) + b"\x10" + uleb(index)

    def store(addr, value):
        return c32(addr) + c32(value) + b"\x36\x02\x00"

    def load(addr):
        return c32(addr) + b"\x28\x02\x00"

    def require_zero(expr, status):
        return expr + b"\x04\x40" + call(5, status) + b"\x0f\x0b"

    types = [ftype([I32, I32], [I32]), ftype([I32] * 4, [I32]),
             ftype([I32], []), ftype([], [])]
    imports = ("args_sizes_get", "environ_sizes_get", "args_get",
               "environ_get", "fd_write", "proc_exit")
    code = b"".join(store(addr, 99) for addr in range(0, 16, 4))
    code += require_zero(call(0, 0, 4), 1) + require_zero(call(1, 8, 12), 1)
    for addr in range(0, 16, 4):
        code += require_zero(load(addr), 1)
    # Empty vectors still get valid, distinct writable storage.
    code += require_zero(call(2, 16, 20), 1) + require_zero(call(3, 24, 28), 1)
    code += require_zero(call(4, 1, 40, 1, 48), 2)
    code += require_zero(load(48) + c32(len(MESSAGE)) + b"\x47", 2)
    body = b"\x00" + code + call(5, 7) + b"\x0b"
    data = struct.pack("<II", 64, len(MESSAGE)) + bytes(16) + MESSAGE
    return (b"\0asm\1\0\0\0" + section(1, vec(types))
            + section(2, vec([name("wasi_snapshot_preview1") + name(n) + b"\x00" + uleb(t)
                              for n, t in zip(imports, (0, 0, 0, 0, 1, 2))]))
            + section(3, b"\x01\x03") + section(5, b"\x01\x00\x01")
            + section(7, vec([name("_start") + b"\x00\x06", name("memory") + b"\x02\x00"]))
            + section(10, vec([uleb(len(body)) + body]))
            + section(11, vec([b"\x00" + c32(40) + b"\x0b" + uleb(len(data)) + data])))


if __name__ == "__main__":
    Path(sys.argv[1]).write_bytes(module())
