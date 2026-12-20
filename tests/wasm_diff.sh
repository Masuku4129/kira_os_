#!/bin/bash
# Сверка JIT x86-64 с интерпретатором на сгенерированных модулях (tests/wasm_gen.py): вывод должен совпасть байт в байт,
# ловушки - совпасть по факту остановки. Использование: tests/wasm_diff.sh ХОСТ-ПРОГРАММА РАБОЧАЯ-ПАПКА [число случайных]
H=$1; W=$2; NR=${3:-60}
rm -rf "$W/ops" "$W/traps" "$W/rnd" "$W/deep"; mkdir -p "$W/ops" "$W/traps" "$W/rnd" "$W/deep"
python3 tests/wasm_gen.py ops "$W/ops" && python3 tests/wasm_gen.py traps "$W/traps" && python3 tests/wasm_gen.py random "$W/rnd" 1 "$NR" && python3 tests/wasm_gen.py deep "$W/deep" || exit 1
# Ordinary guest-visible semantics: compare with an independent byte oracle and
# require the named engine, so a silent JIT fallback cannot pass this fixture.
python3 tests/wasm_gen.py bulk "$W/bulk" || exit 1
fixture="$W/bulk/bulk_overlap.wasm"
printf '%s\n' ABABCDEF CDEFGHGH '12!!!!78' > "$W/bulk/expected"
for mode in jit interp; do
    if [ "$mode" = jit ]; then
        runner=(env -u WASM_NOJIT)
        engine='^wasm: x86-64 native code, '
    else
        runner=(env WASM_NOJIT=1)
        engine='^wasm: interpreter mode
run() {   # режим файл -> нормализованный вывод
    if [ "$1" = i ]; then WASM_NOJIT=1 "$H" "$2" 2>&1; else "$H" "$2" 2>&1; fi | grep -a -v "^wasm: .* functions" | sed -e 's/ in [0-9]* ms//' -e 's/^wasm: stopped: .*/wasm: STOPPED/' -e '/^wasm: x86-64 native code/d' -e '/^wasm: interpreter mode/d'
}
for f in "$W"/ops/*.wasm "$W"/traps/*.wasm "$W"/rnd/*.wasm "$W"/deep/*.wasm; do
    n=$((n+1))
    run j "$f" > "$W/j.out"; run i "$f" > "$W/i.out"
    if "$H" "$f" 2>&1 | grep -aq "native code"; then jitted=$((jitted+1)); fi
    if ! cmp -s "$W/j.out" "$W/i.out"; then bad=$((bad+1)); echo "РАЗЛИЧИЕ: $f"; [ $bad -le 3 ] && cmp "$W/j.out" "$W/i.out" | head -2; fi
done
echo "wasm_diff: $n модулей, из них JIT-компилировано $jitted, различий $bad"
[ $bad -eq 0 ] && [ $jitted -ge $((n * 9 / 10)) ]

    fi
    if ! "${runner[@]}" "$H" "$fixture" > "$W/bulk/$mode.log" 2>&1 ||
        ! grep -aq "$engine" "$W/bulk/$mode.log" ||
        ! grep -aEv '^wasm: ' "$W/bulk/$mode.log" | cmp -s - "$W/bulk/expected"; then
        echo "wasm_diff: bulk-memory conformance failed ($mode)"
        cat "$W/bulk/$mode.log"
        exit 1
    fi
done
echo "wasm_diff: overlap copy in both directions and byte fill (native + interpreter): PASS"
bad=0; n=0; jitted=0
run() {   # режим файл -> нормализованный вывод
    if [ "$1" = i ]; then WASM_NOJIT=1 "$H" "$2" 2>&1; else "$H" "$2" 2>&1; fi | grep -a -v "^wasm: .* functions" | sed -e 's/ in [0-9]* ms//' -e 's/^wasm: stopped: .*/wasm: STOPPED/' -e '/^wasm: x86-64 native code/d' -e '/^wasm: interpreter mode/d'
}
for f in "$W"/ops/*.wasm "$W"/traps/*.wasm "$W"/rnd/*.wasm "$W"/deep/*.wasm; do
    n=$((n+1))
    run j "$f" > "$W/j.out"; run i "$f" > "$W/i.out"
    if "$H" "$f" 2>&1 | grep -aq "native code"; then jitted=$((jitted+1)); fi
    if ! cmp -s "$W/j.out" "$W/i.out"; then bad=$((bad+1)); echo "РАЗЛИЧИЕ: $f"; [ $bad -le 3 ] && cmp "$W/j.out" "$W/i.out" | head -2; fi
done
echo "wasm_diff: $n модулей, из них JIT-компилировано $jitted, различий $bad"
[ $bad -eq 0 ] && [ $jitted -ge $((n * 9 / 10)) ]
