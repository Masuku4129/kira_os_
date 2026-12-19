# Sourced by build_clang.sh. The updater receives the staged disk path.
stage_android_disk() (
    local target="$1" fresh="$2" updater="$3" staged
    shift 3
    if [[ -L "$target" || ( -e "$target" && ! -f "$target" ) ]]; then
        printf 'Android disk: not a regular image: %s\n' "$target" >&2
        exit 1
    fi
    staged=$(mktemp --tmpdir="$(dirname -- "$target")") || exit 1
    trap 'rm -f -- "$staged"' EXIT
    trap 'exit 130' INT
    trap 'exit 143' TERM
    if [[ -f "$target" ]]; then
        cp -- "$target" "$staged" || exit 1
        "$updater" "$staged" "$@" || exit 1
    else
        cp -- "$fresh" "$staged" || exit 1
    fi
    mv -fT -- "$staged" "$target" || exit 1
)
