{
  pkgs,
}:

let
  lib = pkgs.lib;

  kfVersion = hostKConfig.version;

  hostEcm = pkgs.kdePackages.extra-cmake-modules;
  hostKConfig = pkgs.kdePackages.kconfig;
  hostQt = pkgs.qt6Packages.qtbase;
  hostQtTools = pkgs.qt6Packages.qttools;

  # Building the complete host KConfig package would pull its GUI and QML
  # runtime closure into every iOS framework build.  Only the XML-based code
  # generator is executable during a cross build, so keep it in a dedicated
  # native derivation with Qt Core/Xml as its sole Qt dependency.
  kconfigCompiler = pkgs.stdenv.mkDerivation {
    pname = "krita-kconfig-compiler-host";
    version = kfVersion;
    src = hostKConfig.src;

    strictDeps = true;
    # The compiler uses only Qt Core/Xml and never loads Qt plugins.
    dontWrapQtApps = true;
    nativeBuildInputs = [
      hostEcm
      pkgs.cmake
      pkgs.ninja
    ];
    buildInputs = [ hostQt ];

    cmakeBuildType = "Release";
    cmakeFlags = [
      "-DBUILD_QCH=OFF"
      "-DBUILD_SHARED_LIBS=OFF"
      "-DBUILD_TESTING=OFF"
      "-DCMAKE_DISABLE_FIND_PACKAGE_Qt6LinguistTools=TRUE"
      "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=TRUE"
      "-DCMAKE_FIND_USE_PACKAGE_REGISTRY=FALSE"
      "-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=FALSE"
      "-DCMAKE_IGNORE_PREFIX_PATH=/opt/homebrew;/usr/local"
      "-DECM_DIR=${hostEcm}/share/ECM/cmake"
      "-DKCONFIG_USE_GUI=OFF"
      "-DKCONFIG_USE_QML=OFF"
      "-DKF_SKIP_PO_PROCESSING=ON"
      "-DQt6_DIR=${hostQt}/lib/cmake/Qt6"
      "-DUSE_DBUS=OFF"
    ];

    buildPhase = ''
      runHook preBuild
      cmake --build . --target kconfig_compiler --parallel "$NIX_BUILD_CORES"
      runHook postBuild
    '';

    installPhase = ''
      runHook preInstall
      install -Dm755 bin/kconfig_compiler_kf6 -t "$out/libexec/kf6"
      runHook postInstall
    '';

    meta = {
      description = "Minimal native KConfig compiler for Krita iOS cross builds";
      license = hostKConfig.meta.license;
      platforms = [ "aarch64-darwin" ];
    };
  };

  compilerTargets = pkgs.writeText "KF6ConfigCompilerTargets.cmake" ''
    if(NOT TARGET KF6::kconfig_compiler)
      add_executable(KF6::kconfig_compiler IMPORTED GLOBAL)
      set_target_properties(KF6::kconfig_compiler PROPERTIES
        IMPORTED_LOCATION "${kconfigCompiler}/libexec/kf6/kconfig_compiler_kf6"
      )
    endif()
  '';

  kf6HostTooling =
    pkgs.runCommand "krita-kf6-host-tooling-${kfVersion}"
      {
        version = kfVersion;
      }
      ''
        mkdir -p "$out/KF6Config"
        ln -s ${compilerTargets} "$out/KF6Config/KF6ConfigCompilerTargets.cmake"
      '';
in
{
  inherit
    hostEcm
    hostQt
    hostQtTools
    kconfigCompiler
    kf6HostTooling
    ;
}
