#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# Assemble a Windows payload directory from the release archive: unpack the
# archive and replace every DLL and EXE under bin/ and lib/kritaplugins/ with
# the incremental build tree's file of the same name.
#
# The assembly stops before unpacking while the build tree still has work for
# target all. A payload that keeps the archive's older plugin DLLs mixes
# objects from two source states, and the tool plugin then calls a virtual
# function through the earlier table.
#
# usage: windows-payload.sh [--tree DIR] [--zip FILE] OUT_DIR

set -euo pipefail

usage() {
    cat >&2 <<'EOF'
usage: windows-payload.sh [--tree DIR] [--zip FILE] OUT_DIR

  --tree DIR   LibrePaint tree whose incremental Windows build is placed.
               Defaults to the tree that contains this script.
  --zip FILE   Windows release archive that supplies the runtime files.

The script runs "build-incremental windows plan" in the tree and refuses the
payload when target all has work left.
EOF
    exit 2
}

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd -P)"
tree="$repo_root"
zip=""
out=""

while (( $# > 0 )); do
    case "$1" in
        --tree)
            (( $# >= 2 )) || usage
            tree="$2"
            shift 2
            ;;
        --zip)
            (( $# >= 2 )) || usage
            zip="$2"
            shift 2
            ;;
        --help | -h)
            usage
            ;;
        -*)
            usage
            ;;
        *)
            [[ -z "$out" ]] || usage
            out="$1"
            shift
            ;;
    esac
done

[[ -n "$out" ]] || usage
[[ -n "$zip" ]] || { echo "windows-payload: --zip is required" >&2; exit 2; }
[[ -f "$zip" ]] || { echo "windows-payload: archive not found: $zip" >&2; exit 2; }
[[ -f "$tree/scripts/build-incremental" ]] || {
    echo "windows-payload: not a LibrePaint tree: $tree" >&2
    exit 2
}
tree="$(cd -- "$tree" && pwd -P)"

plan_log="$(mktemp)"
cleanup() { rm -f -- "$plan_log"; }
trap cleanup EXIT

echo "tree=$tree"
echo "zip=$zip"

# The plan runs through the tree's direnv shell so that the Windows cross
# compiler and the CMake cache are the ones the build uses.
if ! (cd "$tree" && direnv exec . ./scripts/build-incremental windows plan) \
    >"$plan_log" 2>&1; then
    echo "windows-payload: the build plan failed" >&2
    tail -20 -- "$plan_log" >&2
    exit 5
fi
if ! grep -q 'no work to do' -- "$plan_log"; then
    echo "windows-payload: target all still has work; run" \
        "build-incremental windows build before assembling the payload" >&2
    tail -20 -- "$plan_log" >&2
    exit 6
fi
echo "plan=no work to do"

build_tree="$(cd "$tree" && direnv exec . ./scripts/build-incremental windows path 2>/dev/null | tail -1)"
[[ -f "$build_tree/build.ninja" ]] || {
    echo "windows-payload: no Ninja tree at $build_tree" >&2
    exit 2
}
echo "build_tree=$build_tree"

qtdir="$(grep '^Qt6_DIR' "$build_tree/CMakeCache.txt" | cut -d= -f2)"
qtroot="${qtdir%/lib/cmake/Qt6}"

[[ -d "$out" ]] && chmod -R u+w "$out"
rm -rf -- "$out"
mkdir -p -- "$out/payload"
unzip -q -- "$zip" -d "$out/payload"
chmod -R u+w "$out/payload"
root="$out/payload"

for pair in \
    bin/Qt6Core.dll:bin/Qt6Core.dll \
    bin/Qt6Gui.dll:bin/Qt6Gui.dll \
    bin/Qt6Widgets.dll:bin/Qt6Widgets.dll \
    lib/qt-6/plugins/platforms/qwindows.dll:bin/plugins/platforms/qwindows.dll; do
    f="${pair%%:*}"
    g="${pair##*:}"
    a="$(sha256sum -- "$qtroot/$f" | cut -c1-16)"
    b="$(sha256sum -- "$root/$g" 2>/dev/null | cut -c1-16 || echo missing)"
    echo "qt $f build=$a zip=$b"
    [[ "$a" = "$b" ]] || { echo "Qt mismatch: $f" >&2; exit 3; }
done

declare -A placed=()
replaced=0
same=0
while IFS= read -r -d '' f; do
    name="$(basename -- "$f")"
    mapfile -t cands < <(find "$build_tree" -name "$name" -type f -not -path "*/CMakeFiles/*")
    (( ${#cands[@]} > 0 )) || continue
    if (( ${#cands[@]} > 1 )); then
        echo "ambiguous: $name ${cands[*]}" >&2
        exit 4
    fi
    placed["$name"]="${cands[0]}"
    if cmp -s -- "${cands[0]}" "$f"; then
        same=$((same + 1))
    else
        cp -- "${cands[0]}" "$f"
        replaced=$((replaced + 1))
    fi
done < <(find "$root/bin" "$root/lib/kritaplugins" \( -name '*.dll' -o -name '*.exe' \) -print0)

echo "replaced=$replaced same=$same"

# The tool plugins carry the virtual function tables of libs/tools and
# libs/ui. Both must come from the build tree; a name that no longer exists
# there leaves the archive's older DLL in place.
for name in libkritatools.dll kritadefaulttools.dll; do
    src="${placed[$name]:-}"
    [[ -n "$src" ]] || {
        echo "windows-payload: $name is not in $build_tree;" \
            "build all targets before assembling the payload" >&2
        exit 7
    }
done

for name in libkritatools.dll kritadefaulttools.dll; do
    src="${placed[$name]}"
    target=""
    for dir in "$root/lib/kritaplugins" "$root/bin"; do
        if [[ -f "$dir/$name" ]]; then
            target="$dir/$name"
            break
        fi
    done
    [[ -n "$target" ]] || target="$root/bin/$name"
    echo "dll $name payload_sha256=$(sha256sum -- "$target" | cut -c1-16) payload_mtime=$(stat -c '%y' -- "$target" | cut -c1-19)"
    echo "dll $name tree_sha256=$(sha256sum -- "$src" | cut -c1-16) tree_mtime=$(stat -c '%y' -- "$src" | cut -c1-19)"
    cmp -s -- "$src" "$target" || {
        echo "windows-payload: the payload copy of $name differs from the build tree" >&2
        exit 8
    }
done
echo "libkritaapplicationui.dll $(sha256sum -- "$root/bin/libkritaapplicationui.dll" | cut -c1-16)"

(cd "$out/payload" && zip -qr "../payload.zip" .)
ls -la -- "$out/payload.zip"
