#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
source tools/android_disk_transaction.sh
tool="${1:-tools/kfstool}"
t=$(mktemp -d)
trap 'rm -rf -- "$t"' EXIT
mkdir "$t/Download"
target="$t/Download/kira_disk.img"
fresh="$t/fresh.img"
truncate -s 8M "$fresh"
"$tool" "$fresh" init >/dev/null
printf 'personal data\n' >"$t/personal.txt"
printf 'built program\n' >"$t/app"

apply_payload() {
    local image="$1" final="$2"
    "$tool" "$image" ls / >/dev/null || return 1
    "$tool" "$image" put /bin/first "$t/app" >/dev/null || return 1
    "$tool" "$image" put /bin/second "$final" >/dev/null || return 1
}

stage_android_disk "$target" "$fresh" apply_payload "$t/not-needed"
cmp "$target" "$fresh"
"$tool" "$target" put /data/personal.txt "$t/personal.txt" >/dev/null
cp -- "$target" "$t/before.img"
if stage_android_disk "$target" "$fresh" apply_payload "$t/missing-app" 2>"$t/failure.log"; then
    echo "Android disk: missing payload was not reported" >&2; exit 1
fi
cmp "$t/before.img" "$target"
[[ -z "$(find "$t/Download" -mindepth 1 ! -name kira_disk.img -print -quit)" ]]
stage_android_disk "$target" "$fresh" apply_payload "$t/app"
"$tool" "$target" cat /data/personal.txt >"$t/readback.txt"
cmp "$t/personal.txt" "$t/readback.txt"
"$tool" "$target" cat /bin/second >"$t/readback.txt"
cmp "$t/app" "$t/readback.txt"

# A disk without identifiable KiraFS must not be silently initialized.
: >"$target"
truncate -s 8M "$target"
printf 'original non-Kira disk' | dd of="$target" bs=1 conv=notrunc status=none
cp -- "$target" "$t/invalid-before.img"
if stage_android_disk "$target" "$fresh" apply_payload "$t/app" 2>"$t/not-kfs.log"; then
    echo "Android disk: unknown filesystem not rejected" >&2; exit 1
fi
cmp "$t/invalid-before.img" "$target"
echo "Android disk: fresh install, data preservation, and rollback on failure passed"
