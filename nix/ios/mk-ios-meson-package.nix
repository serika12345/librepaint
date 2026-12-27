{
  lib,
  stdenv,
  stdenvNoCC,
  meson,
  ninja,
  coreutils,
  file,
  findutils,
  gawk,
  gnugrep,
  gnused,
  pkg-config,
  toolchain,
}:

{
  pname,
  version,
  src,
  patches ? [ ],
  mesonFlags ? [ ],
  installTags ? [ ],
  nativeBuildInputs ? [ ],
  nativeInstallCheckInputs ? [ ],
  preConfigure ? "",
  requiredPaths ? [ ],
  staticArchives ? [ ],
  targetDependencies ? [ ],
  extraTargetLinkArgs ? [ ],
  meta ? { },
  ...
}@args:

let
  dependencyEntry = dependency: {
    key = dependency.outPath;
    value = dependency;
  };
  targetDependencyClosure = map (entry: entry.value) (
    builtins.genericClosure {
      startSet = map dependencyEntry targetDependencies;
      operator = entry: map dependencyEntry (entry.value.propagatedBuildInputs or [ ]);
    }
  );
  targetPkgConfigDirs = lib.concatMap (dependency: [
    "${dependency}/lib/pkgconfig"
    "${dependency}/share/pkgconfig"
  ]) targetDependencyClosure;
  targetIncludeArgs = map (dependency: "-I${dependency}/include") targetDependencyClosure;
  targetLibraryArgs = map (dependency: "-L${dependency}/lib") targetDependencyClosure;
  targetCMakePrefixPaths = map (dependency: "${dependency}") targetDependencyClosure;
  effectiveTargetPkgConfigDirs =
    if targetPkgConfigDirs == [ ] then [ "$NIX_BUILD_TOP/empty-pkg-config" ] else targetPkgConfigDirs;
  archiveInspectionHook = import ./inspect-ios-archive.nix { inherit gawk toolchain; };
  mesonString = value: "'${lib.replaceStrings [ "\\" "'" ] [ "\\\\" "\\'" ] value}'";
  mesonArray = values: "[${lib.concatStringsSep ", " (map mesonString values)}]";
  # Packages without install tags keep the plain install command, so their
  # derivations stay unchanged.
  installTagArgs = lib.optionalString (installTags != [ ]) (
    " --tags " + lib.escapeShellArg (lib.concatStringsSep "," installTags)
  );
  nativeToolCommand =
    tool:
    mesonArray [
      "${coreutils}/bin/env"
      "-u"
      "SDKROOT"
      "-u"
      "DEVELOPER_DIR"
      tool
    ];
  targetCompileArgs = [
    "-arch"
    toolchain.architecture
    "-isysroot"
    toolchain.sdkRoot
    "-miphoneos-version-min=${toolchain.deploymentTarget}"
    "-fPIC"
    "-ffile-prefix-map=$NIX_BUILD_TOP=/build"
    "-fdebug-prefix-map=$NIX_BUILD_TOP=/build"
  ];
  targetLinkArgs = [
    "-arch"
    toolchain.architecture
    "-isysroot"
    toolchain.sdkRoot
    "-miphoneos-version-min=${toolchain.deploymentTarget}"
  ];
in
stdenvNoCC.mkDerivation (
  {
    inherit
      pname
      version
      src
      patches
      ;

    strictDeps = true;
    dontStrip = true;
    enableParallelBuilding = true;

    nativeBuildInputs = [
      coreutils
      gawk
      gnused
      meson
      ninja
      pkg-config
      stdenv.cc
    ]
    ++ nativeBuildInputs;

    nativeInstallCheckInputs = [
      coreutils
      file
      findutils
      gnugrep
    ]
    ++ nativeInstallCheckInputs;

    # Static target dependencies remain in the package closure, while their
    # pkg-config directories are exposed only to the cross-machine lookup.
    propagatedBuildInputs = targetDependencies;

    DEVELOPER_DIR = toolchain.developerDir;
    SDKROOT = toolchain.sdkRoot;
    KRITA_IOS_TOOLCHAIN_IDENTITY = toolchain.identity;
    SOURCE_DATE_EPOCH = "1";
    ZERO_AR_DATE = "1";

    # Xcode is available only to the target cross compiler. Native generators
    # use the Nix compiler declared in the separate native machine file.
    __impureHostDeps = toolchain.impureHostDeps;

    preConfigure = preConfigure + ''
      ${toolchain.identityCheck}

      export SOURCE_DATE_EPOCH=1
      export PKG_CONFIG_PATH=
      export PKG_CONFIG_DIR=
      export PKG_CONFIG_LIBDIR=
      export PKG_CONFIG_SYSROOT_DIR=
      export CMAKE_PREFIX_PATH=
      export CMAKE_PREFIX_PATH_FOR_BUILD=
      export PKG_CONFIG_DIR_FOR_BUILD=
      export PKG_CONFIG_LIBDIR_FOR_BUILD=
      export PKG_CONFIG_PATH_FOR_BUILD=
      export PKG_CONFIG_SYSROOT_DIR_FOR_BUILD=
      unset \
        AR_FOR_BUILD CC_FOR_BUILD CC_LD_FOR_BUILD CFLAGS_FOR_BUILD \
        CPP_FOR_BUILD CPPFLAGS_FOR_BUILD CXX_FOR_BUILD CXX_LD_FOR_BUILD \
        CXXFLAGS_FOR_BUILD LDFLAGS_FOR_BUILD LD_FOR_BUILD \
        PKG_CONFIG_FOR_BUILD RANLIB_FOR_BUILD STRIP_FOR_BUILD
      mkdir -p "$NIX_BUILD_TOP/empty-pkg-config"

      cat > "$NIX_BUILD_TOP/ios-cross.ini" <<EOF
      [binaries]
      c = '${toolchain.cc}'
      cpp = '${toolchain.cxx}'
      ar = '${toolchain.ar}'
      ranlib = '${toolchain.ranlib}'
      strip = '${toolchain.strip}'
      pkg-config = '${pkg-config}/bin/pkg-config'

      [host_machine]
      system = 'darwin'
      kernel = 'xnu'
      subsystem = 'ios'
      cpu_family = 'aarch64'
      cpu = '${toolchain.architecture}'
      endian = 'little'

      [properties]
      needs_exe_wrapper = true
      pkg_config_libdir = ${mesonArray effectiveTargetPkgConfigDirs}

      [built-in options]
      c_args = ${mesonArray (targetCompileArgs ++ targetIncludeArgs)}
      cpp_args = ${mesonArray (targetCompileArgs ++ targetIncludeArgs)}
      c_link_args = ${mesonArray (targetLinkArgs ++ targetLibraryArgs ++ extraTargetLinkArgs)}
      cpp_link_args = ${mesonArray (targetLinkArgs ++ targetLibraryArgs ++ extraTargetLinkArgs)}
      cmake_prefix_path = ${mesonArray targetCMakePrefixPaths}
      pkg_config_path = []
      EOF

      # DEVELOPER_DIR would make the Nix compiler wrapper discover Xcode's
      # impure MacOSX SDK even after SDKROOT is cleared.
      cat > "$NIX_BUILD_TOP/native.ini" <<EOF
      [binaries]
      c = ${nativeToolCommand "${stdenv.cc}/bin/cc"}
      cpp = ${nativeToolCommand "${stdenv.cc}/bin/c++"}
      ar = ${nativeToolCommand "${stdenv.cc}/bin/ar"}
      ranlib = ${nativeToolCommand "${stdenv.cc}/bin/ranlib"}
      strip = ${nativeToolCommand "${stdenv.cc}/bin/strip"}
      pkg-config = '${pkg-config}/bin/pkg-config'

      [built-in options]
      cmake_prefix_path = []
      pkg_config_path = []
      EOF
    '';

    configurePhase = ''
      runHook preConfigure

      ${meson}/bin/meson setup build . \
        --cross-file="$NIX_BUILD_TOP/ios-cross.ini" \
        --native-file="$NIX_BUILD_TOP/native.ini" \
        --backend=ninja \
        --buildtype=release \
        --default-library=static \
        --auto-features=disabled \
        --wrap-mode=nofallback \
        --prefix="$out" \
        --bindir=bin \
        --sbindir=sbin \
        --libdir=lib \
        --libexecdir=libexec \
        --includedir=include \
        --datadir=share \
        --mandir=share/man \
        --localedir=share/locale \
        --sysconfdir=etc \
        --localstatedir=var \
        --sharedstatedir=com \
        -Db_staticpic=true \
        ${lib.escapeShellArgs mesonFlags}

      runHook postConfigure
    '';

    buildPhase = ''
      runHook preBuild
      ${meson}/bin/meson compile -C build -j "''${NIX_BUILD_CORES:-1}"
      runHook postBuild
    '';

    installPhase = ''
      runHook preInstall
      ${meson}/bin/meson install -C build --no-rebuild${installTagArgs}
      runHook postInstall
    '';

    doInstallCheck = true;
    installCheckPhase = ''
      runHook preInstallCheck

      for relative_path in ${lib.escapeShellArgs requiredPaths}; do
        if ! test -e "$out/$relative_path"; then
          echo "error: required output is missing: $relative_path" >&2
          exit 1
        fi
      done

      ${archiveInspectionHook}

      archive_index=0
      for relative_archive in ${lib.escapeShellArgs staticArchives}; do
        archive_index=$((archive_index + 1))
        archive="$out/$relative_archive"
        test -f "$archive"

        ${toolchain.ranlib} -D "$archive"
        file "$archive"

        architectures="$(${toolchain.lipo} -archs "$archive")"
        if test "$architectures" != "${toolchain.architecture}"; then
          echo "error: $archive contains '$architectures'; expected exactly ${toolchain.architecture}" >&2
          exit 1
        fi

        expected_member_count="$(${toolchain.ar} -t "$archive" | grep -v '^__.SYMDEF' | wc -l | tr -d ' ')"
        if test "$expected_member_count" -eq 0; then
          echo "error: $archive contains no object members" >&2
          exit 1
        fi
        if ! inspect_ios_archive_members "$archive" "$expected_member_count"; then
          exit 1
        fi
      done

      if grep -R -a -l -F '${toolchain.xcodeApp}' "$out"; then
        echo "error: output contains a reference to the external Xcode installation" >&2
        exit 1
      fi
      if grep -R -a -l -F "$NIX_BUILD_TOP" "$out"; then
        echo "error: output contains a reference to its temporary build directory" >&2
        exit 1
      fi

      runHook postInstallCheck
    '';

    meta = {
      platforms = [ "aarch64-darwin" ];
    }
    // meta;
  }
  // removeAttrs args [
    "installTags"
    "mesonFlags"
    "meta"
    "nativeBuildInputs"
    "nativeInstallCheckInputs"
    "preConfigure"
    "requiredPaths"
    "staticArchives"
    "targetDependencies"
    "extraTargetLinkArgs"
  ]
)
