# Answers the xcrun queries of CMake and Qt inside the Nix sandbox, where
# xcrun and xcodebuild do not run.
{ pkgs, toolchain }:

pkgs.writeShellScriptBin "xcrun" ''
  case "$*" in
    "--sdk iphoneos --show-sdk-path" | "-sdk iphoneos --show-sdk-path")
      echo "${toolchain.sdkRoot}"
      ;;
    "--sdk iphoneos --show-sdk-version")
      echo "${toolchain.sdkVersion}"
      ;;
    "xcodebuild -version")
      ${pkgs.gnused}/bin/sed -n \
        '/<key>CFBundleShortVersionString</{n;s|.*<string>\(.*\)</string>.*|Xcode \1|p}' \
        "${toolchain.xcodeApp}/Contents/version.plist"
      ;;
    *)
      echo "qt-xcrun-shim: unsupported invocation: $*" >&2
      exit 64
      ;;
  esac
''
