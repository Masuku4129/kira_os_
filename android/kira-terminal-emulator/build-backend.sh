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
properties="$work/termux/scripts/properties.sh"
python3 - "$properties" <<'PY_APP'
from pathlib import Path
import sys
p = Path(sys.argv[1])
s = p.read_text()
old = '\nTERMUX_APP__PACKAGE_NAME="com.termux"\n'
assert s.count(old) == 1, "pinned Termux app selector changed"
p.write_text(s.replace(old, '\nTERMUX_APP__PACKAGE_NAME="org.kiraos.terminal"\n'))
PY_APP
git -C "$work/termux" diff -- scripts/properties.sh > "$out/app-prefix.patch"
test -s "$out/app-prefix.patch"
recipe="$work/termux/packages/qemu-system-x86-64-headless/build.sh"
python3 - "$recipe" <<'PY_MIN'
from pathlib import Path
import sys
p = Path(sys.argv[1])
s = p.read_text()
start = "\t\t--disable-stack-protector \\"
end = '\t\t--target-list="$QEMU_TARGETS"'
if s.count(start) != 1 or s.count(end) != 1:
    raise SystemExit("pinned QEMU configure block changed")
i = s.index(start)
j = s.index(end, i) + len(end)
flags = ("--disable-stack-protector", "--without-default-features",
         "--enable-tcg", "--disable-kvm", "--enable-fdt=system",
         "--enable-pixman", "--target-list=aarch64-softmmu")
configured = s[:i] + (" \\" + "\n").join("\t\t" + f for f in flags) + s[j:]
import re
configured, changed = re.subn(r'^TERMUX_PKG_DEPENDS="[^"\n]*"$',
    'TERMUX_PKG_DEPENDS="glib, dtc, libpixman, zlib, libandroid-shmem"', configured, flags=re.M)
assert changed == 1, "pinned recipe dependency declaration changed"
p.write_text(configured)
PY_MIN
git -C "$work/termux" diff -- packages/qemu-system-x86-64-headless/build.sh > "$out/kira-minimal-qemu.patch"
test -s "$out/kira-minimal-qemu.patch"
tar -tf "$work/qemu.tar.xz" | grep '^qemu-11.1.4/pc-bios/' > "$out/upstream-firmware-inventory.txt"
cat > "$work/termux/kira-closure-audit.py" <<'PY_ELF'
import hashlib, json, re, shutil, subprocess, tempfile
from pathlib import Path

exe_debs = sorted(Path("output").glob("qemu-system-aarch64-headless_*_aarch64.deb"))
if len(exe_debs) != 1:
    raise SystemExit("missing unique target package")
lib = Path("/data/data/org.kiraos.terminal/files/usr/lib")
# Only public Android NDK runtime names used by this executable configuration.
platform = {"libc.so", "libm.so", "libdl.so", "liblog.so", "libandroid.so", "libz.so"}
seen = {}
stage = Path("output/relocation-inputs")
stage.mkdir()
def visit(path):
    if path.name in seen:
        return
    elf = subprocess.check_output(["readelf", "-W", "-h", "-l", "-d", str(path)], text=True)
    if not re.search(r"Machine:\s+AArch64", elf):
        raise SystemExit(f"non-AArch64 dependency: {path.name}")
    alignments = [int(l.split()[-1], 16) for l in elf.splitlines() if l.strip().startswith("LOAD ")]
    if not alignments or min(alignments) < 16384:
        raise SystemExit(f"16 KiB ELF load alignment missing: {path.name}")
    needed = re.findall(r"\(NEEDED\).*?\[([^]]+)\]", elf)
    runpath = re.findall(r"\((?:RUNPATH|RPATH)\).*?\[([^]]+)\]", elf)
    shutil.copyfile(path, stage / path.name)
    seen[path.name] = {"sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
                       "needed": needed, "search_paths": runpath, "load_alignment": alignments}
    for name in needed:
        if name not in platform:
            if Path(name).name != name:
                raise SystemExit(f"unexpected DT_NEEDED path: {name}")
            dep = lib / name
            if not dep.is_file():
                raise SystemExit(f"unresolved Termux dependency: {name}")
            visit(dep)
with tempfile.TemporaryDirectory() as d:
    subprocess.run(["dpkg-deb", "-x", str(exe_debs[0]), d], check=True)
    exe, = Path(d).rglob("qemu-system-aarch64")
    visit(exe)
print(json.dumps({"environment": "custom Android build prefix", "objects": seen}, indent=2))
PY_ELF
sudo chown -R 1001:1001 "$work/termux"
docker run --rm --platform linux/amd64 --mount "type=bind,src=$work/termux,dst=/home/builder/termux-packages" "$image" bash -ec '
  cat "$HOME"/lib/android-ndk-r*/source.properties
  ./build-package.sh -a aarch64 qemu-system-x86-64-headless
  python3 kira-closure-audit.py > output/kira-closure.json
' 2>&1 | tee "$out/build.log"
mapfile -t packages < <(find "$work/termux/output" -type f -name 'qemu-system-aarch64-headless_*_aarch64.deb')
test "${#packages[@]}" -eq 1
dpkg-deb -I "${packages[0]}" > "$out/package.txt"
cp "$work/termux/output/kira-closure.json" "$out/"
dpkg-deb -x "${packages[0]}" "$work/pkg"
mapfile -t binaries < <(find "$work/pkg" -type f -name qemu-system-aarch64)
test "${#binaries[@]}" -eq 1
exe=${binaries[0]}
readelf -h -l -d -n "$exe" > "$out/qemu-elf.txt"
grep -Eq 'Machine:[[:space:]]+AArch64' "$out/qemu-elf.txt"
grep -Eq 'Type:[[:space:]]+DYN' "$out/qemu-elf.txt"
grep -Fq 'Requesting program interpreter: /system/bin/linker64' "$out/qemu-elf.txt"
awk '{print $1 "  qemu-system-aarch64"}' < <(sha256sum "$exe") > "$out/qemu-elf-sha256.txt"
python3 - "$work/termux/output/relocation-inputs" "$out" <<'PY_PORTABLE'
import json, re, subprocess, sys
from pathlib import Path
src, out = map(Path, sys.argv[1:])
closure = json.loads((out / 'kira-closure.json').read_text())['objects']
exe = 'qemu-system-aarch64'
mapping = {name: f'libkira_qemu_dep_{i:02}.so'
           for i, name in enumerate(sorted(set(closure) - {exe}))}
mapping[exe] = 'libkira_qemu.so'
private = src.parent / 'private'
private.mkdir()
def call(*args):
    return subprocess.check_output(args, text=True)
report = {}
for old, new in sorted(mapping.items()):
    import shutil
    candidate = private / new
    shutil.copyfile(src / old, candidate)
    opts = ['--page-size', '16384', '--set-rpath', '$ORIGIN']
    if old != exe:
        opts += ['--set-soname', new]
    for needed in closure[old]['needed']:
        if needed in mapping:
            opts += ['--replace-needed', needed, mapping[needed]]
    call('patchelf', *opts, str(candidate))
    elf = call('readelf', '-W', '-h', '-l', '-d', str(candidate))
    needed = re.findall(r'\(NEEDED\).*?\[([^]]+)\]', elf)
    loads = [int(l.split()[-1], 16) for l in elf.splitlines() if l.strip().startswith('LOAD ')]
    expected = [mapping.get(n, n) for n in closure[old]['needed']]
    if sorted(needed) != sorted(expected) or not loads or min(loads) < 16384:
        raise SystemExit(f'ELF closure or alignment changed: {new}')
    if call('patchelf', '--print-rpath', str(candidate)).strip() != '$ORIGIN':
        raise SystemExit(f'ELF RUNPATH is not relative: {new}')
    if old != exe and call('patchelf', '--print-soname', str(candidate)).strip() != new:
        raise SystemExit(f'wrong SONAME: {new}')
    if old == exe and call('patchelf', '--print-interpreter', str(candidate)).strip() != '/system/bin/linker64':
        raise SystemExit('wrong Android interpreter')
    report[new] = {'needed': needed, 'load_alignment': loads,
                   'embedded_termux_prefixes': sorted(set(re.findall(
                       r'/data/(?:data/|user/0/)com\.termux[^\s]*',
                       call('strings', '-a', str(candidate)))))}
(out / 'kira-android-relocation.json').write_text(json.dumps(report, indent=2) + '\n')
if any(v['embedded_termux_prefixes'] for v in report.values()):
    raise SystemExit('source relocation still needed: embedded Termux paths remain; candidate not publishable')
PY_PORTABLE
printf '%s\n' 'Android native linker closure inspected; app UID boot and redistribution not verified.' > "$out/result.txt"
