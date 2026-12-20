#!/bin/bash
# Builds only the fixed exec adapter, not QEMU, APK or an installable runner.
set -euo pipefail
ndk=$(realpath "$1")
out=$2
[[ $(basename "$out") == libkira_runner.so ]] || { echo 'expected libkira_runner.so output' >&2; exit 2; }
grep -Eq '^Pkg.Revision[[:space:]]*=[[:space:]]*27\.2\.12479018[[:space:]]*$' "$ndk/source.properties"
bin="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"
here=$(cd -- "$(dirname -- "$0")" && pwd)
"$bin/aarch64-linux-android26-clang" -std=c17 -O2 -Wall -Wextra -Werror -fPIE -pie \
    -Wl,-z,relro,-z,now -o "$out" "$here/forge_runner.c"
LC_ALL=C "$bin/llvm-readelf" -h -l "$out" | tee /dev/stderr | \
    awk '/Type:.*DYN/ {pie=1} /Machine:.*AArch64/ {arm=1} /program interpreter: \/system\/bin\/linker64/ {bionic=1} END {exit !(pie && arm && bionic)}'
