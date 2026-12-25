{ lib, versions }:

let
  xcodeApp = "/Applications/Xcode.app";
  developerDir = "${xcodeApp}/Contents/Developer";
  toolchainDir = "${developerDir}/Toolchains/XcodeDefault.xctoolchain/usr/bin";
  sdkRoot = "${developerDir}/Platforms/iPhoneOS.platform/Developer/SDKs/iPhoneOS${versions.KRITA_IOS_SDK_VERSION}.sdk";
  xcodeVersionPlist = "${xcodeApp}/Contents/version.plist";
  sdkVersionPlist = "${developerDir}/Platforms/iPhoneOS.platform/version.plist";
in
rec {
  inherit
    developerDir
    sdkRoot
    sdkVersionPlist
    toolchainDir
    xcodeApp
    xcodeVersionPlist
    ;

  architecture = versions.KRITA_IOS_ARCHITECTURE;
  autotoolsHost = "aarch64-apple-darwin";
  deploymentTarget = versions.KRITA_IOS_DEPLOYMENT_TARGET;
  xcodeVersion = versions.KRITA_IOS_XCODE_VERSION;
  xcodeBuildVersion = versions.KRITA_IOS_XCODE_BUILD_VERSION;
  sdkVersion = versions.KRITA_IOS_SDK_VERSION;
  sdkBuildVersion = versions.KRITA_IOS_SDK_BUILD_VERSION;
  clangVersion = versions.KRITA_IOS_CLANG_VERSION;
  clangBuildVersion = versions.KRITA_IOS_CLANG_BUILD_VERSION;

  cc = "${toolchainDir}/clang";
  cxx = "${toolchainDir}/clang++";
  ar = "${toolchainDir}/ar";
  installNameTool = "${toolchainDir}/install_name_tool";
  ld = "${toolchainDir}/ld";
  nm = "${toolchainDir}/nm";
  ranlib = "${toolchainDir}/ranlib";
  strip = "${toolchainDir}/strip";
  tapi = "${toolchainDir}/tapi";
  lipo = "${toolchainDir}/lipo";
  otool = "${toolchainDir}/otool";
  vtool = "${toolchainDir}/vtool";

  impureHostDeps = [
    xcodeApp
  ];

  identity = lib.concatStringsSep ";" [
    "xcode=${versions.KRITA_IOS_XCODE_VERSION}"
    "xcode-build=${versions.KRITA_IOS_XCODE_BUILD_VERSION}"
    "sdk=${versions.KRITA_IOS_SDK_VERSION}"
    "sdk-build=${versions.KRITA_IOS_SDK_BUILD_VERSION}"
    "clang=${versions.KRITA_IOS_CLANG_VERSION}"
    "clang-build=${versions.KRITA_IOS_CLANG_BUILD_VERSION}"
    "deployment=${versions.KRITA_IOS_DEPLOYMENT_TARGET}"
    "architecture=${versions.KRITA_IOS_ARCHITECTURE}"
  ];

  # Shell commands that stop a build when the host Xcode, iPhoneOS SDK or Apple
  # Clang differs from the pinned identity. xcodebuild starts IDE frameworks and
  # crashes inside a Nix Darwin sandbox, so the commands read the XML version
  # plists instead.
  identityCheck = ''
    check_toolchain_value() {
      name="$1"
      actual="$2"
      expected="$3"
      if test "$actual" != "$expected"; then
        echo "error: $name is '$actual'; expected '$expected'" >&2
        exit 1
      fi
    }

    read_plist_string() {
      key="$1"
      plist="$2"
      awk -v key="$key" '
        index($0, "<key>" key "</key>") { found = 1; next }
        found && match($0, /<string>([^<]*)<\/string>/, value) {
          print value[1]
          exit
        }
      ' "$plist"
    }

    actual_xcode_version="$(read_plist_string CFBundleShortVersionString ${xcodeVersionPlist})"
    actual_xcode_build="$(read_plist_string ProductBuildVersion ${xcodeVersionPlist})"
    actual_sdk_version="$(read_plist_string CFBundleShortVersionString ${sdkVersionPlist})"
    actual_sdk_build="$(read_plist_string ProductBuildVersion ${sdkVersionPlist})"
    clang_output="$(${cc} --version | head -n 1)"
    actual_clang_version="$(sed -E 's/^Apple clang version ([^ ]+).*/\1/' <<<"$clang_output")"
    actual_clang_build="$(sed -E 's/^.*\(clang-([^\)]+)\).*$/\1/' <<<"$clang_output")"

    check_toolchain_value "Xcode" "$actual_xcode_version" "${xcodeVersion}"
    check_toolchain_value "Xcode build" "$actual_xcode_build" "${xcodeBuildVersion}"
    check_toolchain_value "iPhoneOS SDK" "$actual_sdk_version" "${sdkVersion}"
    check_toolchain_value "iPhoneOS SDK build" "$actual_sdk_build" "${sdkBuildVersion}"
    check_toolchain_value "Apple Clang" "$actual_clang_version" "${clangVersion}"
    check_toolchain_value "Apple Clang build" "$actual_clang_build" "${clangBuildVersion}"
  '';
}
