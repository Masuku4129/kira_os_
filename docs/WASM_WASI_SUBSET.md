# WebAssembly and WASI subset in KIRA OS

Scope: implemented import contract, master plan C/C5 and N. See [version evidence](VERSIONS.md) for merged checkpoints. This is a map of implemented paths and sampled evidence, not a feature-complete standards or isolation certification.

| Surface | Implementation and evidence |
|---|---|
| Core scalar Wasm | `userland/wasm.c`: i32/i64/f32/f64 arithmetic and conversions, structured control, ordinary and indirect calls, and scalar loads/stores. `wtest`, `ftest`, and `wmix` compare representative results with native programs in host tests. This is not exhaustive opcode/type-stack validation. |
| Linear memory | Tested host growth and bulk copy/fill are specific cases. The identical `bulk_overlap.wasm` fixture executed with real x86-64 JIT and ARM64 interpreter in [run 50599378225](https://github.com/Masuku4129/kira_os_/actions/runs/50599378225). This does not imply other bulk-memory proposals or memory models are supported. |
| Execution engines | The interpreter is portable; x86-64 builds can select native JIT or fall back to interpretation. ARM64 is interpreter-only. A JIT claim requires the actual native-code marker, not a successful run alone. |
| KIRA imports | Project-specific namespace `kira`: `write`, `sleep`, `ticks`, `exit`, `gfx_create`, `gfx_present`, `gfx_event`, `data_size`, `data_read`, `data_close`; KIRA data grants are not WASI filesystem access. |

The full current **`wasi_snapshot_preview1` import allowlist** (see `userland/wasm.c`):

| Imports | KIRA behavior and verification boundary |
|---|---|
| `fd_write` | Console output on open stdout/stderr (1/2), including multiple iovecs. `wasitest` exercises both streams in host tests. |
| `fd_close`, `fd_seek`, `fd_fdstat_get` | Standard descriptors 0–2 only; close is per execution, seek on an open stream returns SPIPE, and fdstat reports console metadata. Host `wasitest` exercises the common lifecycle. No general file descriptors. |
| `clock_time_get` | Monotonic clock only. The existing host test checks nondecreasing samples. |
| `args_sizes_get`, `args_get`, `environ_sizes_get`, `environ_get` | Always empty argv and environment; successful size queries return zero counts and byte sizes. Host `wasitest` exercises size queries; the accepted empty-context fixture also calls both getters with valid writable guest memory. No support claim for nonempty launch arguments or environment. |
| `proc_exit` | Terminates with a requested guest status; existing host `wasitest` checks status 3. |

Imports such as WASI file opens/reads, sockets, and randomness are outside this allowlist; do not infer general Preview1, Preview2, or Component Model compatibility.

## Standalone empty-context fixture

Run `python3 tests/wasi_empty_context.py /tmp/wasi_empty_context.wasm`. The current 536-byte module has SHA-256 `5e7338cf2e2a4037d67fe86443b1a63350ea8ce711f358584cbbdde3e1a241f6`. Expected KIRA output is exactly `wasi: empty argv and environ\n`, then runtime exit status 7; fixture exits 1 on context mismatch and 2 on output failure.

Observed reference execution: Wasmtime 51.0.0 (official Python package), explicitly empty argv/environment, no preopens, produced the expected line and status 7. Node v24.24.0's Preview1 binding succeeded on both zero-size queries but returned 28 (INVAL) on `args_get(16, 20)`; the module then exited 1 without output. This cross-engine difference is recorded as observed behavior, without assigning fault or universal compatibility. The fixture does not test values written to unused vector storage.

## KIRA runners

The identical pinned fixture was run in Work with the optimized GCC host runner from `tests/wasm_host.c`. Both actual x86-64 JIT (768 native bytes) and forced interpreter emitted the exact line and returned code 7. That was a host run, not ARM64 guest evidence.

Reusable commands:

```sh
gcc -O2 -w -I. -o /tmp/kira-wasm-host tests/wasm_host.c -lm
python3 ci/wasi_empty_check.py host --runner /tmp/kira-wasm-host --out wasi-empty/host
python3 ci/wasi_empty_check.py guest --arch x86 --image kira.iso --disk kira.disk --out wasi-empty/x86
python3 ci/wasi_empty_check.py guest --arch arm64 --image kira-arm64.img --disk kira-arm64.disk --out wasi-empty/arm64
```

QEMU checks pin the same module, require the actual engine marker, exact same-PID stdout, runtime and kernel status 7, and positive same-PID PMM cleanup. Work host and both QEMU guest paths were accepted in [#226](https://github.com/Masuku4129/kira_os_/pull/226); physical hardware remains untested.

## Standalone writable-stdio fixture

Generate with `python3 tests/wasi_writable_stdio.py /tmp/wasi_writable_stdio.wasm`.
SHA-256: `330923f2a499ce325e068abfae3d1188761967816a0d04ba95a16a400b125ed3`.
The oracle is stdout exactly `wasi: writable stdio\n`, empty stderr, explicit status 0.
The fixture calls `fd_fdstat_get` for stdout and stderr and checks only the presence of `FD_WRITE` in the base rights. It submits two ciovecs to stdout and verifies the byte count; it also accepts the observed first-ciovec-only short success and completes the second buffer. Neither filetype nor exact rights masks are portable assertions.

Wasmtime 51.0.0, with writable captured stdout/stderr and no preopens, produced the exact oracle. Its initial two-ciovec write in this configuration consumed only the first ciovec; the bounded continuation was needed. The exact module passed in Work with the GCC -O2 KIRA host runner (actual 616-byte x86-64 JIT and forced interpreter), with matching output, empty stderr and status zero. The exact module passed in QEMU on both architectures in [#231](https://github.com/Masuku4129/kira_os_/actions/runs/50610765337), exit 0 with cleanup of 784 pages on x86-64 and 700 on ARM64.

Run the same checker as above with `--fixture writable` on either the `host` or `guest` subcommand, using separate output directories per engine/architecture run. The default remains `empty`. For QEMU, the checker uses a disposable disk, pins the module placed under `/wasm/wasi_writable_stdio.wasm`, and requires the actual engine, exact PID-tagged output, runtime and kernel exit zero, and positive cleanup for that PID.

## Fresh-instance and monotonic-clock acceptance

- `--fixture fresh` starts the same pinned module twice in one guest boot, checks that the two process IDs are distinct, and on each launch requires exact output before and after closing stdout, exit zero and positive cleanup. [Run 50611519193](https://github.com/Masuku4129/kira_os_/actions/runs/50611519193) confirmed two launches in x86-64 and ARM64 QEMU. KIRA console combines the streams; Wasmtime's standalone reference captured them separately.
- `--fixture monotonic` checks three successful `clock_time_get` calls to the supported monotonic clock and requires nondecreasing unsigned values. Equality is allowed; this does not assert elapsed time, timer resolution, accuracy, realtime-clock support or an absolute value. The pinned module is generated by `tests/wasi_monotonic_clock.py`, SHA-256 `01dbe3a752cbe4b62d298939e008daf63e1d112ec4263b19c12877391149ddc7`. Wasmtime 51.0.0 and both Work host engines produced the exact line and exit zero. The guest CI artifact records the actual engine, result and PID-specific cleanup; a host result must not substitute for either guest.

## Non-seekable console acceptance

- `--fixture seek` uses an open stdout descriptor: `fd_seek` must return `SPIPE` (70), and a subsequent ordinary write must still succeed with an exact byte count. The module emits `wasi: console remains writable\n` and exits zero. Generator: `tests/wasi_console_seek.py`; SHA-256 `5aa1d8b44820c4a171ebb9e1667581b26ddb5ceb8c52417f35fa68a8922ec432`.
- Actual Work KIRA host JIT (416 native bytes) and forced interpreter matched. Wasmtime 51.0.0 matched the result when stdout was an inherited POSIX pipe; arbitrary descriptor types are not comparable. The guest CI artifact records the actual engine and PID-specific exit and cleanup.
- The guest fixtures collectively exercise all ten allowed Preview1 imports in particular supported scenarios. This is coverage of the documented subset, not exhaustive path coverage, general Preview1 compatibility, or proof of isolation; real hardware is tracked separately.
