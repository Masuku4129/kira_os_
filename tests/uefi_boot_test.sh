#!/bin/bash
# Загрузка ядра нашим UEFI-загрузчиком (без GRUB) под QEMU + OVMF: GPT/ESP-диск должен дойти до командной строки.
# Нужны: gnu-efi (системный; иначе EFI_INCLUDE/EFI_LIBDIR как у build_uefi.sh), mtools, qemu-system-x86_64, OVMF. Без них тест пропускается (код 0 с пометкой), KIRA_UEFI_REQUIRE=1 делает их обязательными.
set -e
cd "$(dirname "$0")/.."
skip_prereq() {
    if [ "${KIRA_UEFI_REQUIRE:-0}" = 1 ]; then
        printf 'uefi boot: FAIL (missing prerequisite: %s)\n' "$1" >&2
        exit 1
    fi
    printf 'uefi boot: SKIP (missing prerequisite: %s)\n' "$1"
    exit 0
}

CODE=""; VARS=""
ovmf_dirs=(/usr/share/OVMF /usr/share/ovmf /usr/share/edk2/ovmf)
if [ -n "${KIRA_OVMF_DIR:-}" ]; then ovmf_dirs=("$KIRA_OVMF_DIR"); fi
for d in "${ovmf_dirs[@]}"; do
    for suffix in _4M ''; do
        if [ -f "$d/OVMF_CODE$suffix.fd" ] && [ -f "$d/OVMF_VARS$suffix.fd" ]; then
            CODE="$d/OVMF_CODE$suffix.fd"; VARS="$d/OVMF_VARS$suffix.fd"
            break 2
        fi
    done
done
[ -n "$CODE" ] || skip_prereq "matched OVMF CODE/VARS"
for cmd in qemu-system-x86_64 mcopy mformat mmd; do
    command -v "$cmd" >/dev/null || skip_prereq "$cmd"
done
EFI_INC="${EFI_INCLUDE:-/usr/include/efi}"
EFI_LIB="${EFI_LIBDIR:-/usr/lib}"
for path in "$EFI_INC/efi.h" "$EFI_INC/efilib.h" \
            "${EFI_CRT:-$EFI_LIB/crt0-efi-x86_64.o}" "${EFI_LDS:-$EFI_LIB/elf_x86_64_efi.lds}" \
            "$EFI_LIB/libefi.a" "$EFI_LIB/libgnuefi.a"; do
    [ -f "$path" ] || skip_prereq "$path"
done
[ -s kira.bin ] || ./build_clang.sh --no-run
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
if ! bash ./build_uefi.sh "$T/uefi" >"$T/build.log" 2>&1; then
    echo "uefi boot: FAIL (loader build)" >&2
    cat "$T/build.log" >&2
    exit 1
fi
printf 'KIRA-INITRD-TEST\n' > $T/initrd.img
python3 -I tools/mkuefi.py $T/uefi/EFI/BOOT/BOOTX64.EFI $T/uefi/EFI/KIRA/KIRA.ELF $T/kira-uefi.img 64 $T/initrd.img >>$T/build.log 2>&1 || { cat $T/build.log; exit 1; }
cp "$VARS" $T/vars.fd
timeout 90 qemu-system-x86_64 -machine q35 -m 256 -display none -serial file:$T/serial.log \
    -drive if=pflash,format=raw,readonly=on,file="$CODE" -drive if=pflash,format=raw,file=$T/vars.fd \
    -drive file=$T/kira-uefi.img,format=raw,if=virtio -no-reboot >/dev/null 2>&1 &
Q=$!
for i in $(seq 1 80); do
    if grep -aq "Command line ready" $T/serial.log 2>/dev/null; then break; fi
    if grep -aq "Exception Type" $T/serial.log 2>/dev/null; then break; fi
    sleep 1
done
kill $Q 2>/dev/null || true; wait $Q 2>/dev/null || true
LOG=$(tr -d '\033' < $T/serial.log)
for want in "KIRA OS UEFI loader" "Common BootInfo accepted" "[KIRA UEFI] Boot modules: 1" "[KIRA UEFI] Module 0: initrd.img bytes=17 magic=0x4152494B" "BootInfo v1 validated" "Native RSDP accepted" "W^X kernel: ok" "Command line ready"; do
    echo "$LOG" | grep -aqF "$want" || { echo "uefi boot: FAIL - нет строки '$want'"; echo "$LOG" | tail -15; exit 1; }
done
echo "$LOG" | grep -aq "Exception Type" && { echo "uefi boot: FAIL - исключение"; exit 1; }
echo "uefi boot: PASS (own UEFI loader, GPT+ESP, OVMF)"
