#!/bin/bash
# ISO Киры с СОБСТВЕННЫМ загрузчиком, без GRUB:
# tools/mkiso_own.sh kira.bin выход.iso [BOOTX64.EFI KIRA.ELF [initrd.img]]
# Для BIOS-only с initrd передайте "" "" вместо BOOTX64.EFI KIRA.ELF.
#   BIOS: El Torito без эмуляции, образ = stage1cd + stage2 + ядро (stage2 сам читает ядро с компакт-диска, см. arch/x86_64/bios/stage2.asm);
#   UEFI (если даны BOOTX64.EFI и ядро): второй вход El Torito - образ ESP FAT с \EFI\BOOT\BOOTX64.EFI и \EFI\KIRA\KIRA.ELF.
set -e
cd "$(dirname "$0")/.."
KERNEL=$1; OUT=$2; EFI=${3:-}; ELF=${4:-}; INITRD=${5:-}
if { [ -n "$EFI" ] && [ -z "$ELF" ]; } || { [ -z "$EFI" ] && [ -n "$ELF" ]; }; then
    echo "mkiso: EFI application and kernel must be specified together" >&2
    exit 1
fi
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
nasm -f bin arch/x86_64/bios/stage1cd.asm -o $T/s1.bin
nasm -f bin -w+all arch/x86_64/bios/stage2.asm -o $T/s2.bin
mkdir -p $T/iso/boot
module=()
[[ -z "$INITRD" ]] || module+=("$INITRD")
python3 tools/mkbios.py "$T/s1.bin" "$T/s2.bin" "$KERNEL" "$T/iso/boot/kira-bios.img" cd "${module[@]}" >/dev/null
cp "$KERNEL" $T/iso/boot/kira.bin
ARGS=(-b boot/kira-bios.img -no-emul-boot -boot-load-size 34)
if [ -n "$EFI" ]; then
    export MTOOLS_SKIP_CHECK=1
    esp="$T/iso/boot/kira-esp.img"
    mib=1048576
    sizes=$(stat -Lc '%s' "$EFI" "$ELF" "${module[@]}")
    bytes=0
    for size in $sizes; do bytes=$((bytes + size)); done
    esp_mib=$(((bytes + 3*mib - 1)/mib)) # at least 2 MiB for FAT and metadata
    (( esp_mib >= 8 )) || esp_mib=8
    truncate -s "$((esp_mib*mib))" "$esp"
    mformat -i "$esp" -T "$((esp_mib*2048))" -h 64 -s 32 ::
    mmd -i "$esp" ::/EFI ::/EFI/BOOT ::/EFI/KIRA
    mcopy -i "$esp" "$EFI" ::/EFI/BOOT/BOOTX64.EFI
    mcopy -i "$esp" "$ELF" ::/EFI/KIRA/KIRA.ELF
    [[ -z "$INITRD" ]] || mcopy -i "$esp" "$INITRD" ::/EFI/KIRA/INITRD.IMG
    ARGS+=(-eltorito-alt-boot -e boot/kira-esp.img -no-emul-boot)
fi
xorriso -as mkisofs -quiet -o "$OUT" "${ARGS[@]}" -V KIRA "$T/iso"
