# The iPadOS values of the builders in nix/cross.
{
  pkgs,
  toolchain,
  xcrun,
}:

let
  inherit (pkgs) lib;
  inherit (toolchain) sdkRoot toolBin;
  targetFlags = "-arch ${toolchain.architecture} -isysroot ${sdkRoot} -miphoneos-version-min=${toolchain.deploymentTarget}";
  prefixMapFlag = "-ffile-prefix-map=$NIX_BUILD_TOP=/build";
  # Build-machine programs must not see the iPhoneOS SDK.
  nativeCompiler =
    name: "${pkgs.coreutils}/bin/env -u SDKROOT -u DEVELOPER_DIR ${pkgs.stdenv.cc}/bin/${name}";
in
import ../cross {
  inherit pkgs;
  platform = {
    stdenv = pkgs.stdenvNoCC;
    cpu = "aarch64";
    suffix = "ios";
    # The application links its Qt libraries statically.
    sharedLibraries = "OFF";
    host = "aarch64-apple-darwin";
    nativeBuildInputs = [ xcrun ];
    attributes = {
      DEVELOPER_DIR = toolchain.developerDir;
      SDKROOT = sdkRoot;
      ZERO_AR_DATE = "1";
      # Xcode is the only build input outside the store. The daemon exposes it
      # only to derivations that declare it.
      __impureHostDeps = [ toolchain.xcodeApp ];
    };

    tools =
      lib.genAttrs [
        "AR"
        "DSYMUTIL"
        "LD"
        "LIPO"
        "NM"
        "NMEDIT"
        "OBJDUMP"
        "OTOOL"
        "RANLIB"
        "STRIP"
      ] (name: "${toolBin}/${lib.toLower name}")
      // {
        CC = "${toolBin}/clang";
        CXX = "${toolBin}/clang++";
        CPP = "${toolBin}/clang -E ${targetFlags}";
        AR_FOR_BUILD = "${pkgs.stdenv.cc.bintools}/bin/ar";
        CC_FOR_BUILD = nativeCompiler "cc";
        CXX_FOR_BUILD = nativeCompiler "c++";
      };
    compileFlags = "${targetFlags} -fPIC ${prefixMapFlag}";
    linkFlags = targetFlags;

    cmakeEnvironment = lib.genAttrs [ "ASMFLAGS" "CFLAGS" "CXXFLAGS" "OBJCFLAGS" "OBJCXXFLAGS" ] (
      _: prefixMapFlag
    );
    # CMake takes the other tools from the directory of the compiler. libaom
    # names `as` as its assembler unless the caller chooses one.
    cmakeFlags = [
      "-DCMAKE_SYSTEM_NAME=iOS"
      "-DCMAKE_SYSTEM_PROCESSOR=${toolchain.architecture}"
      "-DCMAKE_OSX_ARCHITECTURES=${toolchain.architecture}"
      "-DCMAKE_OSX_DEPLOYMENT_TARGET=${toolchain.deploymentTarget}"
      "-DCMAKE_OSX_SYSROOT=iphoneos"
      "-DCMAKE_C_COMPILER=${toolBin}/clang"
      "-DCMAKE_CXX_COMPILER=${toolBin}/clang++"
      "-DCMAKE_ASM_COMPILER=${toolBin}/clang"
      "-DCMAKE_OBJC_COMPILER=${toolBin}/clang"
      "-DCMAKE_OBJCXX_COMPILER=${toolBin}/clang++"
      "-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY"
      "-DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER"
      "-DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY"
      "-DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY"
      "-DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY"
    ];
    # Flags of a project that uses the target Qt, whose configure checks link
    # executables.
    qtFlags = qtbase: [
      "-DCMAKE_TOOLCHAIN_FILE=${qtbase}/lib/cmake/Qt6/qt.toolchain.cmake"
      "-DCMAKE_TRY_COMPILE_TARGET_TYPE=EXECUTABLE"
      "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=TRUE"
      # Qt promotes the static libraries that it links to global targets.
      "-DCMAKE_FIND_PACKAGE_TARGETS_GLOBAL=ON"
      "-DQT_APPLE_SDK=iphoneos"
      "-DQT_HOST_PATH=${pkgs.qt6.qtbase}"
    ];

    mesonCrossFile = ''
      [host_machine]
      system = 'darwin'
      kernel = 'xnu'
      subsystem = 'ios'
      cpu_family = 'aarch64'
      cpu = '${toolchain.architecture}'
      endian = 'little'

      [properties]
      needs_exe_wrapper = true
    '';
  };
}
