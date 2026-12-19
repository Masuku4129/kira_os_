#!/usr/bin/env bash
# Inspection of actual generated El Torito images, no firmware assumed.
set -euo pipefail
cd "$(dirname "$0")/.."
kernel="${1:-kira.bin}"
efi="${2:-ci-out/uefi/EFI/BOOT/BOOTX64.EFI}"
for f in "$kernel" "$efi"; do
    [[ -s "$f" ]] || { echo "ISO initrd: missing '$f'" >&2; exit 1; }
done
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT

# Exceeds the old fixed 8 MiB ESP, with meaningful bytes at both ends.
printf 'KIRA-INITRD-TEST\n' >"$t/payload.img"
truncate -s 9437184 "$t/payload.img"
printf 'KIRA-END' | dd of="$t/payload.img" bs=1 seek=9437176 conv=notrunc status=none

for mode in with without; do
    initrd=""
    [[ "$mode" != with ]] || initrd="$t/payload.img"
    bash tools/mkiso_own.sh "$kernel" "$t/$mode.iso" "$efi" "$kernel" "$initrd"
    xorriso -osirrox on -indev "$t/$mode.iso" \
        -extract /boot/kira-bios.img "$t/$mode-bios.img" \
        -extract /boot/kira-esp.img "$t/$mode-esp.img" >"$t/extract.log" 2>&1 || { cat "$t/extract.log"; exit 1; }
    python3 - "$t/$mode-bios.img" "$initrd" <<'PY'
import struct, sys, zlib
from pathlib import Path
data = Path(sys.argv[1]).read_bytes()
magic, _, _, _, lba, size, crc, flags = struct.unpack_from("<4s7I", data, 1024 + 16384 - 32)
if magic != b"KBM1":
    raise SystemExit("ISO initrd: invalid BIOS manifest")
if sys.argv[2]:
    want = Path(sys.argv[2]).read_bytes()
    if not flags & 1 or size != len(want) or crc != zlib.crc32(want) or data[lba*512:lba*512+size] != want:
        raise SystemExit("ISO initrd: BIOS payload missing or differs")
elif flags & 1 or any((lba, size, crc)):
    raise SystemExit("ISO initrd: unexpected BIOS payload")
PY
    export MTOOLS_SKIP_CHECK=1
    if [[ -n "$initrd" ]]; then
        mcopy -i "$t/$mode-esp.img" ::/EFI/KIRA/INITRD.IMG "$t/efi-copy.img"
        cmp "$initrd" "$t/efi-copy.img"
    else
        mdir -i "$t/$mode-esp.img" ::/EFI/KIRA/KIRA.ELF >/dev/null
        if mdir -i "$t/$mode-esp.img" ::/EFI/KIRA/INITRD.IMG >/dev/null 2>&1; then
            echo "ISO initrd: unexpected UEFI payload" >&2
            exit 1
        fi
    fi
done
echo "ISO initrd: BIOS and UEFI payloads preserved byte for byte; no-module ISO remains valid"
