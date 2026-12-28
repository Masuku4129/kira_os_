#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
d=$(mktemp -d)
trap 'rm -rf -- "$d"' EXIT
mkdir "$d/private" "$d/bootstrap"
${CC:-cc} -O1 -Wall -DKFS_NO_THREADS -I. -Iarch/x86_64 \
    -o "$d/kfstool" tools/kfstool.c kfs.c store.c sha256.c
for i in old new; do
    truncate -s 8M "$d/$i.disk"
    "$d/kfstool" "$d/$i.disk" init >/dev/null
    printf '%s\n' "$i caller content" > "$d/$i.txt"
    "$d/kfstool" "$d/$i.disk" put /data/test.txt "$d/$i.txt" >/dev/null
done
mkdir "$d/classes"
javac --release 11 -d "$d/classes" android/forge-host/*.java
java -cp "$d/classes" dev.kira.forge.storage.KiraGuestBootstrapTest \
    "$d/old.disk" "$d/new.disk" "$d/bootstrap"
java -cp "$d/classes" dev.kira.forge.storage.KiraDiskTransferTest \
    "$d/old.disk" "$d/new.disk" "$d/private"
cp "$d/private/kira-arm64.disk" "$d/readback.disk"
"$d/kfstool" "$d/readback.disk" cat /data/test.txt > "$d/readback.txt"
cmp "$d/new.txt" "$d/readback.txt"
