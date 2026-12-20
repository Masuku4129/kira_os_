#!/usr/bin/env python3
"""Run a trusted case manifest with bounded POSIX process parallelism.

Each case declares a unique name, an explicit argv array, and timeout_sec.
Commands inherit the runner's working directory and environment. stdout and
stderr are saved separately; log combines both with outcome metadata.
Exit 0 = all cases passed, 1 = at least one case failed, 2 = runner usage/error.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import json
import math
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import time


CASE_NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,127}\Z")
MAX_JOBS = 32
# Only the trusted ARM64 host harness writes this opt-in stdout protocol.
# Never forward raw output or interpolate paths from a child into live messages.
ARM64_PROGRESS = re.compile(
    rb"KIRA_ARM64_RESULT (OK|FAIL) (arm64-[a-z0-9][a-z0-9-]{0,62}) ([0-9]{1,6}\.[0-9])"
)
PROGRESS_POLL_SEC = 0.2
PROGRESS_LINE_LIMIT = 128
PROGRESS_READ_LIMIT = 65536
PROGRESS_MAX_RESULTS = 64


def load_cases(path):
    doc = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(doc, dict) or set(doc) != {"cases"}:
        raise ValueError("spec must contain only a cases array")
    cases = doc["cases"]
    if not isinstance(cases, list) or not cases:
        raise ValueError("cases must be a nonempty array")
    names = set()
    for i, case in enumerate(cases):
        if not isinstance(case, dict) or set(case) != {"name", "argv", "timeout_sec"}:
            raise ValueError(f"case {i}: expected name, argv and timeout_sec")
        name, argv, timeout = case["name"], case["argv"], case["timeout_sec"]
        if not isinstance(name, str) or not CASE_NAME.fullmatch(name):
            raise ValueError(f"case {i}: invalid name")
        if name in names:
            raise ValueError(f"case {i}: duplicate name {name}")
        names.add(name)
        if (not isinstance(argv, list) or not argv or not argv[0]
                or any(not isinstance(arg, str) or "\0" in arg for arg in argv)):
            raise ValueError(f"{name}: argv must be a nonempty array of strings")
        if type(timeout) not in (int, float) or not 0 < timeout <= 86400 or not math.isfinite(timeout):
            raise ValueError(f"{name}: timeout_sec must be positive and at most 86400 seconds")
    return cases


def signal_group(process, sig):
    try:
        os.killpg(process.pid, sig)
        return True
    except ProcessLookupError:
        return False


def finish_group(process):
    """Stop any descendants even if the group leader has already exited."""
    if signal_group(process, signal.SIGTERM):
        deadline = time.monotonic() + 0.25
        while time.monotonic() < deadline:
            process.poll()
            if not signal_group(process, 0):
                break
            time.sleep(0.01)
        else:
            signal_group(process, signal.SIGKILL)
    process.wait(timeout=2)


def case_record(name):
    prefix = f"cases/{name}"
    return {"name": name, "status": "error", "exit_code": None,
            "duration_sec": 0.0, "log": prefix + ".log",
            "stdout": prefix + ".stdout", "stderr": prefix + ".stderr",
            "error": None}


def combine_logs(out, result):
    with (out / result["log"]).open("wb") as stream:
        metadata = {k: result[k] for k in ("name", "status", "exit_code", "duration_sec", "error")}
        stream.write((json.dumps(metadata, ensure_ascii=True) + "\n").encode())
        for channel in ("stdout", "stderr"):
            stream.write(f"\n--- {channel} ---\n".encode())
            with (out / result[channel]).open("rb") as source:
                shutil.copyfileobj(source, stream)


def wait_with_arm64_progress(process, timeout, log_path):
    deadline = time.monotonic() + timeout
    pending = b""
    discarding = False
    seen = set()

    try:
        stream = log_path.open("rb")
    except OSError:
        # Live progress is optional; the child and final archive stay authoritative.
        return process.wait(timeout=timeout)
    with stream:
        def report_available():
            nonlocal pending, discarding
            try:
                chunks = stream.read(PROGRESS_READ_LIMIT).split(b"\n")
            except OSError:
                return
            for index, chunk in enumerate(chunks):
                complete = index != len(chunks) - 1
                if not discarding and len(pending) + len(chunk) <= PROGRESS_LINE_LIMIT:
                    pending += chunk
                    if complete:
                        match = ARM64_PROGRESS.fullmatch(pending)
                        if match and len(seen) < PROGRESS_MAX_RESULTS and match[2] not in seen:
                            seen.add(match[2])
                            state = "SUBPASS" if match[1] == b"OK" else "SUBFAIL"
                            print(f"{state} arm64-platform/{match[2].decode('ascii')} "
                                  f"({match[3].decode('ascii')}s): "
                                  "see scenario result.json and serial.log", flush=True)
                else:
                    discarding = True
                    pending = b""
                if complete:
                    pending = b""
                    discarding = False

        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                report_available()
                return process.wait(timeout=0)
            try:
                code = process.wait(timeout=min(remaining, PROGRESS_POLL_SEC))
            except subprocess.TimeoutExpired:
                report_available()
            else:
                report_available()
                return code


def run_case(case, out):
    result = case_record(case["name"])
    started = time.monotonic()
    process = None
    arm64_progress = (case["name"] == "arm64-platform"
                      and case["argv"][:2] == ["python3", "ci/arm64_vm.py"])
    env = dict(os.environ, KIRA_COLLECT_ARM64_PROGRESS="1") if arm64_progress else None
    try:
        with (out / result["stdout"]).open("wb") as stdout, (out / result["stderr"]).open("wb") as stderr:
            try:
                process = subprocess.Popen(case["argv"], stdin=subprocess.DEVNULL,
                                           stdout=stdout, stderr=stderr, shell=False,
                                           start_new_session=True, env=env)
            except OSError as exc:
                result.update(status="start_error", error=str(exc))
            if process is not None:
                try:
                    if arm64_progress:
                        code = wait_with_arm64_progress(
                            process, case["timeout_sec"], out / result["stdout"])
                    else:
                        code = process.wait(timeout=case["timeout_sec"])
                    result.update(status="passed" if code == 0 else "failed", exit_code=code)
                    if code:
                        result["error"] = f"exit code {code}" if code > 0 else f"signal {-code}"
                except subprocess.TimeoutExpired:
                    result.update(status="timeout", error=f"timeout after {case['timeout_sec']} s")
                finally:
                    finish_group(process)
                    result["exit_code"] = process.returncode
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        result.update(status="error", error=str(exc))
    result["duration_sec"] = round(time.monotonic() - started, 6)
    try:
        combine_logs(out, result)
    except OSError as exc:
        prior = result["error"]
        result.update(status="error", error=f"{prior + '; ' if prior else ''}log I/O: {exc}")
    return result


def report_case(out, result):
    name = result["name"]
    print(f"{result['status'].upper()} {name} "
          f"({result['duration_sec']:.3f}s): {result['log']}", flush=True)
    if result["status"] == "passed":
        return
    if result["error"]:
        for line in result["error"][:2048].splitlines()[-8:]:
            print(f"[{name}] {line}", flush=True)
    for channel in ("stderr", "stdout"):
        try:
            path = out / result[channel]
            with path.open("rb") as stream:
                size = stream.seek(0, os.SEEK_END)
                stream.seek(max(0, size - 2048))
                lines = stream.read(2048).decode("utf-8", errors="replace").splitlines()
        except OSError:
            continue
        if lines:
            for line in lines[-8:]:
                print(f"[{name} {channel}] {line}", flush=True)
            break


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--spec", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--jobs", default=1, type=int)
    args = parser.parse_args()
    if not 1 <= args.jobs <= MAX_JOBS:
        parser.error(f"--jobs must be between 1 and {MAX_JOBS}")
    if not hasattr(os, "killpg"):
        parser.error("this runner requires POSIX process groups")
    started = time.monotonic()
    try:
        cases = load_cases(args.spec)
        (args.out / "cases").mkdir(parents=True, exist_ok=True)
        summary_path = args.out / "summary.json"
        summary_path.unlink(missing_ok=True)
        results = [None] * len(cases)
        with ThreadPoolExecutor(max_workers=min(args.jobs, len(cases))) as pool:
            jobs = {pool.submit(run_case, case, args.out): i for i, case in enumerate(cases)}
            for job in as_completed(jobs):
                i = jobs[job]
                try:
                    result = job.result()
                except Exception as exc:
                    result = case_record(cases[i]["name"])
                    result.update(error=f"runner error: {exc}")
                results[i] = result
                report_case(args.out, result)
        failed = sum(row["status"] != "passed" for row in results)
        summary = {"total": len(results), "failed": failed,
                   "duration_sec": round(time.monotonic() - started, 6), "cases": results}
        pending = args.out / "summary.json.tmp"
        pending.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
        pending.replace(summary_path)
    except (OSError, ValueError) as exc:
        print(f"retain_results: {exc}", file=sys.stderr)
        return 2
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
