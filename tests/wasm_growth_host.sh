#!/bin/bash
# Called by run_host_tests.sh after the ordinary WASM fixtures are built.
set -euo pipefail
runner=$1
out=$2
for fixture in declared runtime; do
    for mode in jit interpreter; do
        log="$out/wgrow-$fixture-$mode.txt"
        if [ "$mode" = jit ]; then
            env -u WASM_NOJIT UBSAN_OPTIONS=halt_on_error=1 ASAN_OPTIONS=detect_leaks=0 \
                "$runner" "build-wasm/wgrow-$fixture.wasm" > "$log" 2>&1 || { cat "$log"; exit 1; }
            grep -Eq '^wasm: x86-64 native code, [1-9][0-9]* bytes \(JIT\)$' "$log" || { cat "$log"; exit 1; }
        else
            env WASM_NOJIT=1 UBSAN_OPTIONS=halt_on_error=1 ASAN_OPTIONS=detect_leaks=0 \
                "$runner" "build-wasm/wgrow-$fixture.wasm" > "$log" 2>&1 || { cat "$log"; exit 1; }
            grep -Fxq 'wasm: interpreter mode' "$log" || { cat "$log"; exit 1; }
        fi
        grep -Fxq 'wgrow: successful growth, exact limit refusal and preserved data' "$log" || { cat "$log"; exit 1; }
        grep -Eq '^wasm: finished with code 0 in [0-9]+ ms$' "$log" || { cat "$log"; exit 1; }
        echo "wasm: memory.grow $fixture boundary passed ($mode)"
    done
done
