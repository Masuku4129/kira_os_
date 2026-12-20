#!/usr/bin/env bash
set -euo pipefail
out=$(realpath -m "${1:?audit output directory required}")
mkdir -p "$out"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
source_ref=153db634a66f44029fd9b41836619de04417af78
qemu_hash=2ec793f6eb71425797906837e05f7539df2ba580810d5bcfcbb06f2dc9b07458
image=ghcr.io/termux/package-builder@sha256:a58b8997261502293853b8e59005de40c8f691e05ec04dc4dd48b7bbc6f5072b
printf '%s\n' "$source_ref" "$qemu_hash" "$image" > "$out/inputs.txt"
docker pull "$image"
git init -q "$work/termux"
git -C "$work/termux" remote add origin https://github.com/termux/termux-packages.git
git -C "$work/termux" fetch --no-tags --depth=1 origin "$source_ref"
git -C "$work/termux" checkout --detach FETCH_HEAD
test "$(git -C "$work/termux" rev-parse HEAD)" = "$source_ref"
(
  cd "$work/termux"
  find packages/qemu-system-x86-64-headless -type f -print0 | sort -z | xargs -0 sha256sum
) > "$out/termux-qemu-recipe-sha256.txt"
curl --fail --silent --show-error --location --retry 3 https://download.qemu.org/qemu-11.1.4.tar.xz -o "$work/qemu.tar.xz"
printf '%s  %s\n' "$qemu_hash" "$work/qemu.tar.xz" | sha256sum -c
for notice in COPYING COPYING.LIB; do
  tar -xOf "$work/qemu.tar.xz" "qemu-11.1.4/$notice" > "$out/QEMU-$notice"
done
toolchain="$work/termux/scripts/build/toolchain/termux_setup_toolchain_30.sh"
sha256sum "$toolchain" > "$out/ndk-staging-upstream-sha256.txt"
python3 - "$toolchain" <<'PY'
from pathlib import Path
import sys
p = Path(sys.argv[1])
s = p.read_text()
start = '\tif ! mountpoint -q "${TERMUX_STANDALONE_TOOLCHAIN}"; then\n\t\tfuse-overlayfs '
if s.count(start) != 1:
    raise SystemExit('pinned NDK 30 FUSE block not found exactly once')
i = s.index(start)
end = '\n\tfi\n'
j = s.index(end, i) + len(end)
old = s[i:j]
if 'lowerdir="${NDK}/toolchains/llvm/prebuilt/linux-x86_64"' not in old:
    raise SystemExit('pinned NDK lower directory differs')
new = '''\t# Storage-only change: use a private copy rather than a FUSE mount.
\tif [ ! -f "${TERMUX_STANDALONE_TOOLCHAIN}/.termux-standalone-toolchain" ]; then
\t\tcp -a --reflink=auto "${NDK}/toolchains/llvm/prebuilt/linux-x86_64/." "${TERMUX_STANDALONE_TOOLCHAIN}/"
\tfi
'''
p.write_text(s[:i] + new + s[j:])
PY
git -C "$work/termux" diff -- scripts/build/toolchain/termux_setup_toolchain_30.sh > "$out/ndk-staging.patch"
test -s "$out/ndk-staging.patch"
sha256sum "$toolchain" > "$out/ndk-staging-effective-sha256.txt"
sudo chown -R 1001:1001 "$work/termux"
docker run --rm --platform linux/amd64 --mount "type=bind,src=$work/termux,dst=/home/builder/termux-packages" "$image" bash -ec '
  cat "$HOME"/lib/android-ndk-r*/source.properties
  ./build-package.sh -i -a aarch64 qemu-system-x86-64-headless
' 2>&1 | tee "$out/build.log"
mapfile -t packages < <(find "$work/termux/output" -type f -name 'qemu-system-aarch64-headless_*_aarch64.deb')
test "${#packages[@]}" -eq 1
dpkg-deb -I "${packages[0]}" > "$out/package.txt"
dpkg-deb -x "${packages[0]}" "$work/pkg"
mapfile -t binaries < <(find "$work/pkg" -type f -name qemu-system-aarch64)
test "${#binaries[@]}" -eq 1
exe=${binaries[0]}
readelf -h -l -d -n "$exe" > "$out/qemu-elf.txt"
grep -Eq 'Machine:[[:space:]]+AArch64' "$out/qemu-elf.txt"
grep -Eq 'Type:[[:space:]]+DYN' "$out/qemu-elf.txt"
grep -Fq 'Requesting program interpreter: /system/bin/linker64' "$out/qemu-elf.txt"
awk '{print $1 "  qemu-system-aarch64"}' < <(sha256sum "$exe") > "$out/qemu-elf-sha256.txt"
printf '%s\n' 'Termux Android AArch64 candidate built from source; no Forge/app boot verified.' > "$out/result.txt"
