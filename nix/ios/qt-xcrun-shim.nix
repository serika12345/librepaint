{
  lib,
  writeShellScriptBin,
  toolchain,
}:

assert lib.assertMsg (toolchain ? sdkRoot) "qt-xcrun-shim requires toolchain.sdkRoot";
assert lib.assertMsg (toolchain ? sdkVersion) "qt-xcrun-shim requires toolchain.sdkVersion";
assert lib.assertMsg (toolchain ? xcodeVersion) "qt-xcrun-shim requires toolchain.xcodeVersion";
assert lib.assertMsg (
  toolchain ? xcodeBuildVersion
) "qt-xcrun-shim requires toolchain.xcodeBuildVersion";

writeShellScriptBin "xcrun" ''
  set -eu

  # Qt uses --sdk while CMake's Darwin platform module uses -sdk. Keep
  # their observed calls separate so a new query fails closed.
  if [ "$#" -eq 3 ] && [ "$2" = "iphoneos" ]; then
    case "$1:$3" in
      --sdk:--show-sdk-path | -sdk:--show-sdk-path)
        printf '%s\n' ${lib.escapeShellArg toolchain.sdkRoot}
        exit 0
        ;;
      --sdk:--show-sdk-version)
        printf '%s\n' ${lib.escapeShellArg toolchain.sdkVersion}
        exit 0
        ;;
    esac
  fi

  if [ "$#" -eq 2 ] \
    && [ "$1" = "xcodebuild" ] \
    && [ "$2" = "-version" ]; then
    printf 'Xcode %s\nBuild version %s\n' \
      ${lib.escapeShellArg toolchain.xcodeVersion} \
      ${lib.escapeShellArg toolchain.xcodeBuildVersion}
    exit 0
  fi

  printf 'qt-xcrun-shim: unsupported invocation:' >&2
  printf ' %s' "$@" >&2
  printf '\n' >&2
  exit 64
''
