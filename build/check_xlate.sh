#!/bin/bash
# Verify a translator without requiring a particular vendor package.
set -euo pipefail
export LC_ALL=C
dylib=$1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
[[ $(/usr/bin/lipo -archs "$dylib") == x86_64 ]]
/usr/bin/codesign --verify --strict "$dylib"
symbols() {
    /usr/bin/nm -gU "$1" | awk '$3 ~ /^_nvmtl_/ {print $3}' | sort -u
}
symbols "$dylib" > "$work/actual"
cp "$(dirname "$0")/xlate.exports" "$work/expected"
if [[ -n "${2:-}" ]]; then
    if [[ -d "$2" ]]; then
        find "$2" -type f -name libnvmtl_translate.dylib > "$work/reference"
        [[ $(wc -l < "$work/reference") -eq 1 ]] || { echo "Expected one reference translator in $2" >&2; exit 2; }
        ref=$(cat "$work/reference")
    else
        ref=$2
    fi
    symbols "$ref" > "$work/vendor"
    [[ -s "$work/vendor" ]] || { echo "No translator exports in reference" >&2; exit 2; }
    cat "$work/vendor" >> "$work/expected"
fi
sort -u "$work/expected" > "$work/required"
comm -23 "$work/required" "$work/actual" > "$work/gone"
if [[ -s "$work/gone" ]]; then
    echo 'Missing translator symbols' >&2
    cat "$work/gone" >&2
    exit 1
fi
# grep -q in a strings pipeline can terminate the producer with SIGPIPE and
# make a successful match fail under pipefail. Read the image directly.
for marker in NVMTL_NO_BINDLESS_ALL NVMTL_NO_TIER2_FIXED; do
    grep -aFq -- "$marker" "$dylib" || { echo "Missing translator marker $marker" >&2; exit 1; }
done
echo "Verified $(awk 'END {print NR}' "$work/required") translator exports and both mode switches"
