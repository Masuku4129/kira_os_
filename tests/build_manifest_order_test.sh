#!/usr/bin/env bash
# Verify that a stale x86 manifest beside progs.c cannot shadow ARM64's.
set -euo pipefail
cd "$(dirname "$0")/.."
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/arm64"
cp progs.c "$T/progs.c"
printf 'KIRA_MANIFEST_X86_FIXTURE\n' >"$T/manifest.h"
printf 'KIRA_MANIFEST_ARM64_FIXTURE\n' >"$T/arm64/manifest.h"
check() {
    local expected=$1 wrong=$2 arch=$3
    shift 3
    "${CC:-cc}" -ffreestanding -E -P "$@" -I"arch/$arch" -I. "$T/progs.c" >"$T/out"
    if ! grep -Fxq "$expected" "$T/out" || grep -Fxq "$wrong" "$T/out"; then
        printf 'FAIL: generated manifest selection for %s (expected %s)\n' "$arch" "$expected" >&2
        exit 1
    fi
}
check KIRA_MANIFEST_X86_FIXTURE KIRA_MANIFEST_ARM64_FIXTURE x86_64 -I"$T"
check KIRA_MANIFEST_ARM64_FIXTURE KIRA_MANIFEST_X86_FIXTURE aarch64 -I"$T/arm64" -I"$T"
echo "generated program manifests: selected independently for x86-64 and ARM64"
