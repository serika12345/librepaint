#!/usr/bin/env bash
# Builds the Android pen reference APK with the LibrePaint Android Nix profile.
# The app is Java plus one NDK GLES shared library; Gradle is not used.
#
# Usage:
#   scripts/perf/android-predict/reference/build-install.sh [--install] [--serial SERIAL]
#
# --install installs the built APK on the tablet and starts it. Without the
# option the script only writes reference.apk and prints its path.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd -P)
repo_root=$(cd "$here/../../../.." && pwd -P)
profile=${ANDROID_INCREMENTAL_PROFILE:-$repo_root/build/nix-profiles/android-incremental/profile}
pkg=io.github.serika12345.librepaint.reference
activity=$pkg/.ReferenceActivity
serial=${ANDROID_SERIAL:-}
do_install=0

while (( $# > 0 )); do
    case "$1" in
        --install) do_install=1; shift ;;
        --serial) [[ $# -ge 2 ]] || exit 2; serial=$2; shift 2 ;;
        *) echo "usage: $0 [--install] [--serial SERIAL]" >&2; exit 2 ;;
    esac
done

if [ ! -r "$profile" ]; then
    echo "error: cannot read the Nix profile at $profile" >&2
    echo "hint: run 'build-incremental android configure' first" >&2
    exit 1
fi

json_value() {
    sed -n "s/.*\"$1\": {\"type\": \"exported\", \"value\": \"\\([^\"]*\\)\"}.*/\\1/p" "$profile" | head -n1
}

android_sdk=$(sed -n 's/.*export ANDROID_SDK_ROOT=\([^\\]*\).*/\1/p' "$profile" | head -n1)
android_ndk=$(sed -n 's/.*export ANDROID_NDK_ROOT=\([^\\]*\).*/\1/p' "$profile" | head -n1)
java_home=$(json_value JAVA_HOME)
if [ -z "$android_sdk" ] || [ -z "$android_ndk" ] || [ -z "$java_home" ]; then
    echo "error: the Nix profile does not define ANDROID_SDK_ROOT, ANDROID_NDK_ROOT and JAVA_HOME" >&2
    exit 1
fi
export PATH=$java_home/bin:$PATH

build_tools=$(find -L "$android_sdk/build-tools" -mindepth 1 -maxdepth 1 -type d | sort -V | tail -n1)
android_jar=$(find -L "$android_sdk/platforms" -mindepth 2 -maxdepth 2 -name android.jar | sort -V | tail -n1)
aapt2=$build_tools/aapt2
d8=$build_tools/d8
zipalign=$build_tools/zipalign
apksigner=$build_tools/apksigner
javac=$java_home/bin/javac
keytool=$java_home/bin/keytool
adb=$android_sdk/platform-tools/adb
abi=arm64-v8a
triple=aarch64-linux-android
api=29
clang=$android_ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/${triple}${api}-clang++

for tool in "$aapt2" "$d8" "$zipalign" "$apksigner" "$javac" "$keytool" "$clang"; do
    if [ ! -x "$tool" ]; then
        echo "error: missing tool $tool" >&2
        exit 1
    fi
done

out=$here/out
rm -rf "$out"
mkdir -p "$out/gen" "$out/classes" "$out/dex" "$out/lib/$abi" "$out/apk/lib/$abi"

"$aapt2" link -o "$out/unsigned.apk" -I "$android_jar" \
    --manifest "$here/AndroidManifest.xml" --java "$out/gen"

mapfile -t sources < <(find "$here/src" "$out/gen" -name '*.java')
"$javac" --release 11 -classpath "$android_jar" -d "$out/classes" "${sources[@]}"

"$d8" --release --lib "$android_jar" --min-api "$api" --output "$out/dex" \
    $(find "$out/classes" -name '*.class')

"$clang" -shared -fPIC -O2 -std=c++17 -Wall -Wextra -static-libstdc++ \
    -Wl,-z,max-page-size=16384 \
    -o "$out/lib/$abi/libreference.so" "$here/jni/reference_gl.cpp" \
    -lEGL -lGLESv2 -landroid -llog

cp "$out/dex/classes.dex" "$out/apk/classes.dex"
cp "$out/lib/$abi/libreference.so" "$out/apk/lib/$abi/libreference.so"
(cd "$out/apk" && zip -q "$out/unsigned.apk" classes.dex "lib/$abi/libreference.so")

"$zipalign" -P 16 -f 4 "$out/unsigned.apk" "$out/aligned.apk"

keystore=$here/reference.keystore
if [ ! -f "$keystore" ]; then
    "$keytool" -genkeypair -keystore "$keystore" -storepass referencepass \
        -keypass referencepass -alias reference -keyalg RSA -keysize 2048 \
        -validity 10000 -dname "CN=LibrePaint Android Reference, O=LibrePaint, C=JP"
fi

"$apksigner" sign --ks "$keystore" --ks-pass pass:referencepass \
    --key-pass pass:referencepass --ks-key-alias reference \
    --out "$here/reference.apk" "$out/aligned.apk"
"$apksigner" verify "$here/reference.apk"
echo "apk: $here/reference.apk"

if (( do_install == 0 )); then
    exit 0
fi

if [ -z "$serial" ]; then
    serial=$("$adb" devices | awk '/^192\.168\.100\.15:[0-9]+[[:space:]]+device/ {print $1; exit}')
fi
if [ -z "$serial" ]; then
    echo "error: the tablet is not available over adb" >&2
    "$adb" devices -l >&2
    exit 1
fi

"$adb" -s "$serial" install -r "$here/reference.apk"
"$adb" -s "$serial" shell am start -n "$activity"
echo "installed $pkg and started $activity"
