"""Bounded, informational QEMU guest_errors log summaries.

QEMU logs may include firmware errors and are buffered independently of the
serial prompt. A size snapshot divides observed bytes, not ownership.
"""
import os
from pathlib import Path


PATTERNS = {"invalid_reads": b"Invalid read at addr", "invalid_writes": b"Invalid write at addr"}


def summarize_qemu_log(path, marker, block_size=65536):
    if block_size < 1:
        raise ValueError("QEMU log block size must be positive")
    path = Path(path)
    try:
        log = path.open("rb")
    except FileNotFoundError:
        return {"path": path.name, "boundary": "log-missing", "observed_offset": marker}

    with log:
        length = os.fstat(log.fileno()).st_size
        valid = marker is not None and 0 <= marker <= length
        report = {"path": path.name, "observed_offset": marker, "bytes": length,
                  "boundary": "observed" if valid else ("not-observed" if marker is None else "out-of-range"),
                  "total": dict.fromkeys(PATTERNS, 0)}
        for part in ("before_marker", "after_marker", "crossing_marker"):
            report[part] = dict.fromkeys(PATTERNS, 0) if valid else None
        offset = 0
        tails = dict.fromkeys(PATTERNS, b"")
        while offset < length:
            block = log.read(min(block_size, length - offset))
            if not block:
                raise OSError("QEMU log shrank while reading")
            for key, pattern in PATTERNS.items():
                tail = tails[key]
                joined = tail + block
                origin = offset - len(tail)
                pos = 0
                while (match := joined.find(pattern, pos)) != -1:
                    pos = match + len(pattern)
                    report["total"][key] += 1
                    if valid:
                        part = ("before_marker" if origin + pos <= marker else
                                "after_marker" if origin + match >= marker else "crossing_marker")
                        report[part][key] += 1
                tails[key] = joined[max(pos, len(joined) - len(pattern) + 1):]
            offset += len(block)
    return report
