#!/usr/bin/env bash
# Verify exit-status routing only; no firmware or guest is being run here.
set -euo pipefail
cd "$(dirname "$0")/.."
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir -p "$T"/{tests,bin,efi,lib,ovmf}
cp tests/uefi_boot_test.sh "$T/tests/"
touch "$T/ovmf/"{OVMF_CODE_4M.fd,OVMF_VARS_4M.fd} "$T/efi/"{efi.h,efilib.h} \
      "$T/lib/"{crt0-efi-x86_64.o,elf_x86_64_efi.lds,libefi.a,libgnuefi.a}
printf 'kernel fixture\n' >"$T/kira.bin"
for cmd in qemu-system-x86_64 mcopy mformat mmd; do
    printf '#!/bin/sh\nexit 99\n' >"$T/bin/$cmd"
    chmod +x "$T/bin/$cmd"
done
cat >"$T/build_uefi.sh" <<'STUB'
#!/usr/bin/env bash
echo "synthetic compile failure" >&2
exit 23
STUB
export PATH="$T/bin:$PATH" EFI_INCLUDE="$T/efi" EFI_LIBDIR="$T/lib" KIRA_OVMF_DIR="$T/ovmf"
export EFI_CRT="$T/lib/crt0-efi-x86_64.o" EFI_LDS="$T/lib/elf_x86_64_efi.lds"
run() { KIRA_UEFI_REQUIRE="$1" bash "$T/tests/uefi_boot_test.sh" >"$T/out" 2>&1; }
require_no_success() {
    if run "$1"; then cat "$T/out"; echo "FAIL: unexpected exit status 0" >&2; exit 1; fi
}
require_no_success 0
grep -Fq 'FAIL (loader build)' "$T/out"
grep -Fq 'synthetic compile failure' "$T/out"
rm "$T/efi/efilib.h"
run 0
grep -Fq 'SKIP (missing prerequisite:' "$T/out"
if grep -Fq 'synthetic compile failure' "$T/out"; then cat "$T/out"; exit 1; fi
require_no_success 1
grep -Fq 'FAIL (missing prerequisite:' "$T/out"
# A CODE/VARS size mismatch in the same folder is not a usable pair.
touch "$T/efi/efilib.h" "$T/ovmf/OVMF_VARS.fd"
rm "$T/ovmf/OVMF_VARS_4M.fd"
run 0
grep -Fq 'SKIP (missing prerequisite: matched OVMF CODE/VARS)' "$T/out"
echo 'uefi boot wrapper: compiler failure, optional and required prerequisites, matched firmware pair passed'
