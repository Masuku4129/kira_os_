#!/usr/bin/env python3
"""Offline KiraFS transaction proof for one test slot; not a Forge installer.

Use a dedicated, unmounted image and its cooperative sidecar lock. A human
supplies a SHA-256 pin obtained through a trusted offline channel. This is
integrity under that operator pin, not publisher authentication. No code
executes, and the guest loader does not consume this test namespace.
"""
import argparse
import fcntl
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import tempfile

ROOT = "/forge-proof"
SELECTOR = ROOT + "/selector.json"
MAX_PAYLOAD = 4 * 1024 * 1024
MACHINES = {"x86_64": 62, "arm64": 183}


def valid_digest(value):
    return isinstance(value, str) and re.fullmatch(r"[a-f0-9]{64}", value) is not None


def digest(data):
    return hashlib.sha256(data).hexdigest()


def preflight(data, arch, pin):
    if not valid_digest(pin) or digest(data) != pin:
        raise ValueError("payload does not match the operator SHA-256 pin")
    if len(data) < 64 or len(data) > MAX_PAYLOAD or data[:7] != b"\x7fELF\x02\x01\x01":
        raise ValueError("expected bounded little-endian ELF64 test payload")
    kind, machine, version = struct.unpack_from("<HHI", data, 16)
    if (kind, machine, version) != (2, MACHINES[arch], 1):
        raise ValueError("expected an executable ELF64 for the selected slot architecture")


def object_path(pin):
    return f"{ROOT}/objects/{pin[:32]}/{pin[32:]}"


def kfs(a, *args):
    return subprocess.run([a.kfstool, a.image, *args], check=True, capture_output=True,
                          timeout=30).stdout


def write(a, path, data):
    with tempfile.NamedTemporaryFile() as staging:
        staging.write(data)
        staging.flush()
        kfs(a, "put", path, staging.name)
    if kfs(a, "cat", path) != data:
        raise ValueError(f"fresh reopen did not return the written bytes: {path}")


def load(a):
    s = json.loads(kfs(a, "cat", SELECTOR))
    if (not isinstance(s, dict) or set(s) != {"format", "arch", "active", "previous"}
            or s["format"] != 1 or not isinstance(s["arch"], str) or s["arch"] not in MACHINES
            or any(s[k] is not None and not valid_digest(s[k]) for k in ("active", "previous"))
            or (s["previous"] is not None and s["previous"] == s["active"])
            or (s["active"] is None and s["previous"] is not None)):
        raise ValueError("invalid test selector")
    return s


def save(a, state):
    write(a, SELECTOR, (json.dumps(state, sort_keys=True) + "\n").encode())
    if load(a) != state:
        raise ValueError("selector could not be verified after reopening the image")


def check_object(a, arch, pin):
    if pin is not None:
        preflight(kfs(a, "cat", object_path(pin)), arch, pin)


def command(a):
    # All invocations of this offline tool use the same path-based sidecar lock.
    # This cannot exclude QEMU, kfstool, aliases/hardlinks, or other tools.
    with a.image.with_suffix(a.image.suffix + ".forge-proof.lock").open("a+b") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if a.action == "init":
            with a.image.open("xb") as image:
                image.truncate(16 * 1024 * 1024)
            kfs(a, "init")
            state = {"format": 1, "arch": a.arch, "active": None, "previous": None}
            save(a, state)
            return state
        state = load(a)
        for key in ("active", "previous"):
            check_object(a, state["arch"], state[key])
        if a.action == "publish":
            with a.elf.open("rb") as package:
                data = package.read(MAX_PAYLOAD + 1)
            preflight(data, state["arch"], a.sha256)
            if a.sha256 == state["active"]:
                return state
            if a.sha256 != state["previous"]:
                # Store read-verified staged bytes before the only publish point.
                write(a, object_path(a.sha256), data)
            state.update(active=a.sha256, previous=state["active"])
            save(a, state)
        elif a.action == "rollback":
            if state["previous"] is None:
                raise ValueError("no prior generation to roll back to")
            state.update(active=state["previous"], previous=None)
            save(a, state)
        return state


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kfstool", type=Path, default=Path("tools/kfstool"))
    parser.add_argument("--image", type=Path, required=True)
    sub = parser.add_subparsers(dest="action", required=True)
    init = sub.add_parser("init")
    init.add_argument("--arch", choices=tuple(MACHINES), required=True)
    publish = sub.add_parser("publish")
    publish.add_argument("--elf", type=Path, required=True)
    publish.add_argument("--sha256", required=True)
    sub.add_parser("status")
    sub.add_parser("rollback")
    a = parser.parse_args()
    a.kfstool = a.kfstool.resolve()
    a.image = a.image.resolve()
    try:
        print(json.dumps(command(a), sort_keys=True))
    except subprocess.CalledProcessError as e:
        parser.exit(1, e.stderr.decode(errors="replace") or str(e) + "\n")
    except (OSError, ValueError, subprocess.TimeoutExpired) as e:
        parser.exit(1, f"forge proof: {e}\n")


if __name__ == "__main__":
    main()
