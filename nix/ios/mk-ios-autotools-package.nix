{
  lib,
  stdenv,
  stdenvNoCC,
  coreutils,
  file,
  findutils,
  gawk,
  gnugrep,
  gnused,
  gnumake,
  pkg-config,
  toolchain,
}:

{
  pname,
  version,
  src,
  patches ? [ ],
  configureFlags ? [ ],
  configureCache ? { },
  configureScript ? "./configure",
  skipConfigure ? false,
  makeTargets ? [ [ ] ],
  installTargets ? [ [ "install" ] ],
  nativeBuildInputs ? [ ],
  nativeInstallCheckInputs ? [ ],
  preConfigure ? "",
  requiredPaths ? [ ],
  staticArchives ? [ ],
  targetDependencies ? [ ],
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
  targetIncludeFlags = lib.concatStringsSep " " (
    map (dependency: "-I${dependency}/include") targetDependencyClosure
  );
  targetLibraryFlags = lib.concatStringsSep " " (
    map (dependency: "-L${dependency}/lib") targetDependencyClosure
  );
  targetPkgConfigPath = lib.concatStringsSep ":" (
    lib.concatMap (dependency: [
      "${dependency}/lib/pkgconfig"
      "${dependency}/share/pkgconfig"
    ]) targetDependencyClosure
  );
  targetPkgConfigLibDir =
    if targetPkgConfigPath == "" then "$NIX_BUILD_TOP/empty-pkg-config" else targetPkgConfigPath;
  archiveInspectionHook = import ./inspect-ios-archive.nix { inherit gawk toolchain; };
  configureCacheExports = lib.concatStringsSep "\n" (
    lib.mapAttrsToList (name: value: "export ${name}=${lib.escapeShellArg value}") configureCache
  );
  buildCommands = lib.concatStringsSep "\n" (
    map (target: ''
      make -j"''${NIX_BUILD_CORES:-1}" ${lib.escapeShellArgs target}
    '') makeTargets
  );
  installCommands = lib.concatStringsSep "\n" (
    map (target: "make ${lib.escapeShellArgs target}") installTargets
  );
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
      file
      findutils
      gawk
      gnugrep
      gnused
      gnumake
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

    # Static target dependencies must remain in the output closure so an
    # individual package can be cached and consumed without a mutable prefix.
    propagatedBuildInputs = targetDependencies;

    DEVELOPER_DIR = toolchain.developerDir;
    SDKROOT = toolchain.sdkRoot;
    KRITA_IOS_TOOLCHAIN_IDENTITY = toolchain.identity;
    SOURCE_DATE_EPOCH = "1";
    ZERO_AR_DATE = "1";

    # Xcode is the only non-store target build input. Host probes use the pure
    # native stdenv compiler and explicitly discard the iPhoneOS SDKROOT.
    __impureHostDeps = toolchain.impureHostDeps;

    preConfigure = preConfigure + ''
      ${toolchain.identityCheck}

      ios_target_flags="-arch ${toolchain.architecture} -isysroot ${toolchain.sdkRoot} -miphoneos-version-min=${toolchain.deploymentTarget}"

      export CC="${toolchain.cc}"
      export CXX="${toolchain.cxx}"
      export CPP="${toolchain.cc} -E $ios_target_flags"
      export AR="${toolchain.ar}"
      export RANLIB="${toolchain.ranlib}"
      export STRIP="${toolchain.strip}"
      export LD="${toolchain.toolchainDir}/ld"
      export NM="${toolchain.toolchainDir}/nm"
      export OBJDUMP="${toolchain.toolchainDir}/objdump"
      export DSYMUTIL="${toolchain.toolchainDir}/dsymutil"
      export NMEDIT="${toolchain.toolchainDir}/nmedit"
      export LIPO="${toolchain.lipo}"
      export OTOOL="${toolchain.otool}"

      # Some Autoconf projects probe build-machine executables even while
      # cross compiling. Keep those probes pure and away from the iPhone SDK.
      export CC_FOR_BUILD="${coreutils}/bin/env -u SDKROOT ${stdenv.cc}/bin/cc"

      export SOURCE_DATE_EPOCH=1
      export CFLAGS="$ios_target_flags -fPIC -ffile-prefix-map=$NIX_BUILD_TOP=/build -fdebug-prefix-map=$NIX_BUILD_TOP=/build"
      export CXXFLAGS="$CFLAGS"
      export CPPFLAGS="${targetIncludeFlags}"
      export LDFLAGS="$ios_target_flags ${targetLibraryFlags}"

      # pkg-config is a host tool, but it may only resolve declared iOS
      # target dependencies. An SDK sysroot must not prefix Nix store paths.
      export PKG_CONFIG="${pkg-config}/bin/pkg-config"
      export PKG_CONFIG_PATH=
      export PKG_CONFIG_DIR=
      mkdir -p "$NIX_BUILD_TOP/empty-pkg-config"
      export PKG_CONFIG_LIBDIR="${targetPkgConfigLibDir}"
      export PKG_CONFIG_SYSROOT_DIR=
    '';

    configurePhase = ''
      ${configureCacheExports}

      runHook preConfigure

      ${lib.optionalString (!skipConfigure) ''
        ${lib.escapeShellArg configureScript} \
          --build=${stdenvNoCC.buildPlatform.config} \
          --host=${toolchain.autotoolsHost} \
          --prefix="$out" \
          --libdir="$out/lib" \
          --disable-shared \
          --enable-static \
          ${lib.escapeShellArgs configureFlags}
      ''}

      runHook postConfigure
    '';

    buildPhase = ''
      runHook preBuild
      ${buildCommands}
      runHook postBuild
    '';

    installPhase = ''
      runHook preInstall
      ${installCommands}

      # Libtool installs a .la file next to every library and has no option
      # to skip it. Consumers link through pkg-config and CMake package
      # files, so this one step drops the .la files, as the packaging helpers
      # of Fedora, Gentoo and Debian do.
      if test -d "$out"; then
        find "$out" -type f -name '*.la' -delete
      fi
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

        # Normalize archive metadata before it enters the Nix store/cache.
        # Apple ranlib's -D mode writes deterministic symbol-table timestamps.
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
    "configureCache"
    "configureFlags"
    "configureScript"
    "installTargets"
    "makeTargets"
    "meta"
    "nativeBuildInputs"
    "nativeInstallCheckInputs"
    "preConfigure"
    "requiredPaths"
    "skipConfigure"
    "staticArchives"
    "targetDependencies"
  ]
)
