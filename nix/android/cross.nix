# The Android values of the builders in nix/cross.
{ android, pkgs }:

let
  pageSizeFlag = "-Wl,-z,max-page-size=16384";
in
import ../cross {
  inherit pkgs;
  platform = {
    inherit (pkgs) stdenv;
    inherit (android) cpu;
    suffix = "android-${android.abi}";
    # The application loads Qt and the libraries on top of it at run time.
    sharedLibraries = "ON";
    host = android.triple;
    nativeBuildInputs = [ ];
    attributes = {
      ANDROID_NDK_HOME = android.ndkRoot;
      ANDROID_NDK_ROOT = android.ndkRoot;
      dontPatchELF = true;
    };

    tools = {
      AR = "${android.toolBin}/llvm-ar";
      CC = android.clang;
      CXX = "${android.clang}++";
      LD = "${android.toolBin}/ld.lld";
      NM = "${android.toolBin}/llvm-nm";
      RANLIB = "${android.toolBin}/llvm-ranlib";
      STRIP = "${android.toolBin}/llvm-strip";
    };
    compileFlags = "-fPIC";
    linkFlags = pageSizeFlag;

    cmakeEnvironment = { };
    cmakeFlags = [
      "-DCMAKE_TOOLCHAIN_FILE=${android.ndkRoot}/build/cmake/android.toolchain.cmake"
      "-DANDROID_ABI=${android.abi}"
      "-DANDROID_PLATFORM=android-${android.apiLevel}"
      "-DANDROID_STL=c++_shared"
      "-DCMAKE_POLICY_VERSION_MINIMUM=3.5"
      "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=TRUE"
      "-DCMAKE_SHARED_LINKER_FLAGS=${pageSizeFlag}"
      "-DCMAKE_MODULE_LINKER_FLAGS=${pageSizeFlag}"
    ];
    # Flags of a project that uses the target Qt. The last value of a CMake
    # variable wins, so the toolchain file of Qt replaces the one of the NDK.
    qtFlags = qtbase: [
      "-DCMAKE_TOOLCHAIN_FILE=${qtbase}/lib/cmake/Qt6/qt.toolchain.cmake"
      "-DEGL_INCLUDE_DIR=${android.sysroot}/usr/include"
      "-DEGL_LIBRARY=${android.platformLibDir}/libEGL.so"
      "-DGLESv2_INCLUDE_DIR=${android.sysroot}/usr/include"
      "-DGLESv2_LIBRARY=${android.platformLibDir}/libGLESv2.so"
      "-DQT_HOST_PATH=${pkgs.qt6.qtbase}"
    ];

    mesonCrossFile = ''
      [host_machine]
      system = 'android'
      cpu_family = '${android.cpu}'
      cpu = '${android.cpu}'
      endian = 'little'

      [properties]
      sys_root = '${android.sysroot}'
    '';
  };
}
