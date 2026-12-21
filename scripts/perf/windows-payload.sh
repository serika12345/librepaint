#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# Assemble a Windows payload directory from the release archive: unpack the
# archive and replace every DLL and EXE under bin/ and lib/kritaplugins/ with
# the incremental build tree's file of the same name.
#
# The assembly stops before unpacking while the build tree still has work for
# target all, except for the outputs listed in allowed_work below. A payload
# that keeps the archive's older plugin DLLs mixes objects from two source
# states, and the tool plugin then calls a virtual function through the earlier
# table.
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
payload when target all reports work that allowed_work does not list.
EOF
    exit 2
}

# Remaining work that the assembly accepts after a full build of target all.
# Each entry holds an output path pattern and the reason that the output
# leaves every DLL the payload takes from the build tree unchanged. The plan
# still reports these outputs, so the tree never reaches "no work to do".
allowed_work=(
    "CMakeFiles/pofiles-*|the po stamp file is never written, so the plan repeats the mo generation, and the mo files change no product DLL"
    "CMakeFiles/tsfiles-*|the ts stamp file is never written, so the plan repeats the ts generation, and the ts files change no product DLL"
    "bin/kritawebpexport.dll|the prepare step rewrites auxiliary/libwebpmux.dll.a on every run, so this plugin relinks from the same objects"
)

allowed_reason() {
    local entry pattern
    for entry in "${allowed_work[@]}"; do
        pattern="${entry%%|*}"
        # shellcheck disable=SC2053
        if [[ "$1" == $pattern ]]; then
            printf '%s\n' "${entry#*|}"
            return 0
        fi
    done
    return 1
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
explain_log="$(mktemp)"
cleanup() { rm -f -- "$plan_log" "$explain_log"; }
trap cleanup EXIT

echo "tree=$tree"
echo "zip=$zip"

build_tree="$(cd "$tree" && direnv exec . ./scripts/build-incremental windows path 2>/dev/null | tail -1)"
[[ -f "$build_tree/build.ninja" ]] || {
    echo "windows-payload: no Ninja tree at $build_tree" >&2
    exit 2
}
echo "build_tree=$build_tree"

# The plan runs through the tree's direnv shell so that the Windows cross
# compiler and the CMake cache are the ones the build uses.
if ! (cd "$tree" && direnv exec . ./scripts/build-incremental windows plan) \
    >"$plan_log" 2>&1; then
    echo "windows-payload: the build plan failed" >&2
    tail -20 -- "$plan_log" >&2
    exit 5
fi
if grep -q 'no work to do' -- "$plan_log"; then
    echo "plan=no work to do"
else
    # The plan prints one line per edge without the output path. A dry run
    # with the explain log names the output behind every line, so each
    # remaining edge is matched against allowed_work by its output.
    if ! (cd "$tree" && direnv exec . ninja -C "$build_tree" -n -d explain all) \
        >/dev/null 2>"$explain_log"; then
        echo "windows-payload: the build plan failed" >&2
        tail -20 -- "$explain_log" >&2
        exit 5
    fi
    mapfile -t remaining < <(
        awk '/^ninja explain: output /{print $4}' "$explain_log" | sort -u
    )
    (( ${#remaining[@]} > 0 )) || {
        echo "windows-payload: the plan reports work that the explain log" \
            "does not name; run build-incremental windows plan" >&2
        tail -20 -- "$plan_log" >&2
        exit 6
    }
    disallowed=()
    for output in "${remaining[@]}"; do
        if reason="$(allowed_reason "$output")"; then
            echo "plan=allowed $output ($reason)"
        else
            disallowed+=("$output")
        fi
    done
    (( ${#disallowed[@]} == 0 )) || {
        echo "windows-payload: target all still has work; run" \
            "build-incremental windows build before assembling the payload" >&2
        printf '  %s\n' "${disallowed[@]}" >&2
        exit 6
    }
fi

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

# The AOSP stroke prediction model and its notice belong in the payload at
# the path the packaged application searches; the release archive lacks them.
mkdir -p -- "$root/share/krita/predictor"
cp -- "$tree/krita/data/predictor/motion_predictor_model.tflite" "$root/share/krita/predictor/"
cp -- "$tree/krita/data/predictor/AOSP-NOTICE.txt" "$root/share/krita/predictor/"

(cd "$out/payload" && zip -qr "../payload.zip" .)
ls -la -- "$out/payload.zip"
