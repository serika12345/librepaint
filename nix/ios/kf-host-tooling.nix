{
  pkgs,
  versions,
}:

let
  lib = pkgs.lib;

  kfVersion = versions.KRITA_IOS_KF_VERSION;
  qtVersion = versions.KRITA_IOS_QT_VERSION;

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
    # The compiler uses only Qt Core/Xml and never loads Qt plugins.  Keep its
    # native executable unwrapped so the output contract remains one file.
    dontWrapQtApps = true;
    nativeBuildInputs = [
      hostEcm
      pkgs.cmake
      pkgs.coreutils
      pkgs.findutils
      pkgs.gnugrep
      pkgs.gnused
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

      compiler_list="$NIX_BUILD_TOP/kconfig-compiler-list"
      find . -type f -name kconfig_compiler_kf6 -perm -111 -print > "$compiler_list"
      compiler_count="$(wc -l < "$compiler_list" | tr -d ' ')"
      if test "$compiler_count" -ne 1; then
        echo "error: expected exactly one native kconfig_compiler_kf6; found $compiler_count" >&2
        cat "$compiler_list" >&2
        exit 1
      fi

      compiler="$(sed -n '1p' "$compiler_list")"
      install -Dm755 "$compiler" "$out/libexec/kf6/kconfig_compiler_kf6"

      runHook postInstall
    '';

    doInstallCheck = true;
    installCheckPhase = ''
      runHook preInstallCheck

      compiler="$out/libexec/kf6/kconfig_compiler_kf6"
      extra_entries="$(find "$out" \( -type f -o -type l \) ! -path "$compiler" -print)"
      if test -n "$extra_entries"; then
        echo "error: host KConfig output contains entries other than kconfig_compiler_kf6" >&2
        printf '%s\n' "$extra_entries" >&2
        exit 1
      fi

      runHook postInstallCheck
    '';

    passthru = {
      inherit
        hostEcm
        hostQt
        ;
      patches = [ ];
    };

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
        passthru = {
          inherit
            hostEcm
            hostQt
            hostQtTools
            kconfigCompiler
            ;
          ecmDir = "${hostEcm}/share/ECM/cmake";
          linguistToolsDir = "${hostQtTools}/lib/cmake/Qt6LinguistTools";
        };
      }
      ''
        mkdir -p "$out/KF6Config"
        ln -s ${compilerTargets} "$out/KF6Config/KF6ConfigCompilerTargets.cmake"
      '';
in
assert lib.assertMsg (
  hostEcm.version == kfVersion
) "host ECM ${hostEcm.version} does not match pinned KF ${kfVersion}";
assert lib.assertMsg (
  hostKConfig.version == kfVersion
) "host KConfig ${hostKConfig.version} does not match pinned KF ${kfVersion}";
assert lib.assertMsg (
  hostQt.version == qtVersion
) "host Qt ${hostQt.version} does not match pinned Qt ${qtVersion}";
assert lib.assertMsg (
  hostQtTools.version == qtVersion
) "host Qt tools ${hostQtTools.version} do not match pinned Qt ${qtVersion}";
{
  inherit
    hostEcm
    hostQt
    hostQtTools
    kconfigCompiler
    kf6HostTooling
    ;
}
