#!/usr/bin/env bash
# Builds the black full-screen APK and installs it on the measurement tablet.
# Uses the aapt2, d8, apksigner and adb from the LibrePaint Android incremental
# Nix profile. Gradle is not used.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
repo_root=$(cd "$here/../../../.." && pwd -P)
profile=${ANDROID_INCREMENTAL_PROFILE:-$repo_root/build/nix-profiles/android-incremental/profile}
pkg=io.github.serika12345.librepaint.blank
activity=$pkg/.BlankActivity
serial=${ANDROID_SERIAL:-}

if [ ! -r "$profile" ]; then
    echo "error: cannot read the Nix profile at $profile" >&2
    echo "hint: run 'build-incremental android configure' first" >&2
    exit 1
fi

json_value() {
    sed -n "s/.*\"$1\": {\"type\": \"exported\", \"value\": \"\\([^\"]*\\)\"}.*/\\1/p" "$profile" | head -n1
}

android_sdk=$(sed -n 's/.*export ANDROID_SDK_ROOT=\([^\\]*\).*/\1/p' "$profile" | head -n1)
java_home=$(json_value JAVA_HOME)
if [ -z "$android_sdk" ] || [ -z "$java_home" ]; then
    echo "error: the Nix profile does not define ANDROID_SDK_ROOT and JAVA_HOME" >&2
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

for tool in "$aapt2" "$d8" "$zipalign" "$apksigner" "$javac" "$keytool" "$adb"; do
    if [ ! -x "$tool" ]; then
        echo "error: missing tool $tool" >&2
        exit 1
    fi
done

out=$here/out
rm -rf "$out"
mkdir -p "$out/gen" "$out/classes" "$out/dex"

"$aapt2" compile --dir "$here/res" -o "$out/res.zip"
"$aapt2" link -o "$out/unsigned.apk" -I "$android_jar" \
    --manifest "$here/AndroidManifest.xml" "$out/res.zip" --java "$out/gen"

mapfile -t sources < <(find "$here/src" "$out/gen" -name '*.java')
"$javac" --release 11 -classpath "$android_jar" -d "$out/classes" "${sources[@]}"

"$d8" --release --lib "$android_jar" --min-api 29 --output "$out/dex" \
    $(find "$out/classes" -name '*.class')

(cd "$out/dex" && zip -q "$out/unsigned.apk" classes.dex)

"$zipalign" -f 4 "$out/unsigned.apk" "$out/aligned.apk"

keystore=$here/blank.keystore
if [ ! -f "$keystore" ]; then
    "$keytool" -genkeypair -keystore "$keystore" -storepass blankpass \
        -keypass blankpass -alias blank -keyalg RSA -keysize 2048 \
        -validity 10000 -dname "CN=LibrePaint Blank, O=LibrePaint, C=JP"
fi

"$apksigner" sign --ks "$keystore" --ks-pass pass:blankpass \
    --key-pass pass:blankpass --ks-key-alias blank \
    --out "$here/blank.apk" "$out/aligned.apk"
"$apksigner" verify "$here/blank.apk"

if [ -z "$serial" ]; then
    serial=$("$adb" devices | awk '/^192\.168\.100\.15:[0-9]+[[:space:]]+device/ {print $1; exit}')
fi
if [ -z "$serial" ]; then
    echo "error: the tablet is not available over adb" >&2
    "$adb" devices -l >&2
    exit 1
fi

if "$adb" -s "$serial" shell pidof io.github.serika12345.librepaint >/dev/null 2>&1 \
    || "$adb" -s "$serial" shell pidof io.github.serika12345.librepaint.dev >/dev/null 2>&1; then
    echo "error: LibrePaint is running on the device; not touching it" >&2
    exit 1
fi

# A blank copy signed with another key has to be removed before it can be
# replaced; the app holds no state, so this is safe.
if ! "$adb" -s "$serial" install -r -d "$here/blank.apk"; then
    "$adb" -s "$serial" uninstall "$pkg" >/dev/null 2>&1 || true
    "$adb" -s "$serial" install "$here/blank.apk"
fi
"$adb" -s "$serial" shell am start -n "$activity"

echo "installed $pkg and started $activity"
