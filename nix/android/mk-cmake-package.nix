{
  android,
  pkgs,
}:

{
  pname,
  version,
  src,
  cmakeFlags ? [ ],
  cmakeSourceDir ? ".",
  cmakeToolchainFile ? "${android.ndkRoot}/build/cmake/android.toolchain.cmake",
  dependencies ? [ ],
  nativeBuildInputs ? [ ],
  patches ? [ ],
  preConfigureCommands ? "",
  postInstall ? "",
  requiredPaths ? [ ],
  meta ? { },
}:

let
  inherit (pkgs) lib;
  dependencyPrefixPath = lib.concatStringsSep ";" (map toString dependencies);
  dependencyPkgConfigPath = lib.concatMapStringsSep ":" (
    dependency: "${dependency}/lib/pkgconfig:${dependency}/share/pkgconfig"
  ) dependencies;
in
pkgs.stdenv.mkDerivation {
  inherit
    meta
    patches
    pname
    src
    version
    ;
  strictDeps = true;
  dontPatchELF = true;
  dontStrip = true;

  nativeBuildInputs = [
    pkgs.cmake
    pkgs.ninja
    pkgs.pkg-config
  ]
  ++ nativeBuildInputs;

  configurePhase = ''
      runHook preConfigure

      export ANDROID_NDK_HOME=${android.ndkRoot}
      export ANDROID_NDK_ROOT=${android.ndkRoot}
      export PKG_CONFIG_LIBDIR=${dependencyPkgConfigPath}
      export PKG_CONFIG_PATH=
      export PKG_CONFIG_SYSROOT_DIR=

    ${preConfigureCommands}
    cmake -S ${cmakeSourceDir} -B build -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE=${cmakeToolchainFile} \
        -DANDROID_ABI=${android.abi} \
        -DANDROID_PLATFORM=android-${android.apiLevel} \
        -DANDROID_STL=c++_shared \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
        -DCMAKE_FIND_PACKAGE_PREFER_CONFIG=TRUE \
      "-DCMAKE_FIND_ROOT_PATH=${dependencyPrefixPath}" \
        -DCMAKE_INSTALL_PREFIX="$out" \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
        -DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,max-page-size=16384 \
        -DCMAKE_MODULE_LINKER_FLAGS=-Wl,-z,max-page-size=16384 \
        ${lib.escapeShellArgs cmakeFlags}

      runHook postConfigure
  '';

  buildPhase = ''
    runHook preBuild
    cmake --build build --parallel "$NIX_BUILD_CORES"
    runHook postBuild
  '';

  installPhase = ''
    runHook preInstall
    cmake --install build
    ${postInstall}
    runHook postInstall
  '';

  doInstallCheck = true;
  installCheckPhase = ''
    runHook preInstallCheck
    ${lib.concatMapStringsSep "\n" (path: ''
      test -e "$out/${path}"
    '') requiredPaths}
    runHook postInstallCheck
  '';

  propagatedBuildInputs = dependencies;
}
