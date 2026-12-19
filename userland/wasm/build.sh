#!/bin/bash
# Модули WebAssembly (один файл для x86-64 и ARM64) -> build-wasm/*.wasm. Нужны clang и wasm-ld (пакет lld).
set -e
cd "$(dirname "$0")/../.."
mkdir -p build-wasm
WF="--target=wasm32 -O2 -nostdlib -ffreestanding -fno-builtin -Iuserland/wasm"
clang $WF -c userland/wasm/kwlib.c -o build-wasm/kwlib.o
for m in wtest ftest wgfx wmix wexit; do
    mem=262144; [ $m = wgfx ] && mem=524288                      # кадр 320x200 - 250 КБ
    clang $WF -c userland/wasm/$m.c -o build-wasm/$m.o
    wasm-ld --no-entry --export=kmain -z stack-size=65536 --initial-memory=$mem build-wasm/$m.o build-wasm/kwlib.o -o build-wasm/$m.wasm
done
# проверка WASI 0.1 (точка входа _start, как у модулей wasm32-wasi)
clang $WF -c userland/wasm/wasitest.c -o build-wasm/wasitest.o
wasm-ld --no-entry --export=_start -z stack-size=65536 --initial-memory=262144 build-wasm/wasitest.o -o build-wasm/wasitest.wasm
# тот же wmix без оптимизации: много local.tee/local.set и пересылок через память - другие формы кода для предкомпилятора
clang $WF -O0 -c userland/wasm/wmix.c -o build-wasm/wmix0.o
wasm-ld --no-entry --export=kmain -z stack-size=65536 --initial-memory=262144 build-wasm/wmix0.o build-wasm/kwlib.o -o build-wasm/wmix0.wasm
# Штатная проверка memory.grow: declared max=5 и cap=32 при declared max=40.
for mode in declared runtime; do
    case "$mode" in
        declared) limit=5; maximum=327680 ;;
        runtime) limit=32; maximum=2621440 ;;
    esac
    clang $WF -DWGROW_LIMIT=$limit -c userland/wasm/wgrow.c -o build-wasm/wgrow-$mode.o
    wasm-ld --no-entry --export=kmain -z stack-size=65536 --initial-memory=262144 --max-memory=$maximum \
        build-wasm/wgrow-$mode.o -o build-wasm/wgrow-$mode.wasm
done
