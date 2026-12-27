{
  android,
  pkgs,
}:

{
  pname,
  version,
  src,
  configureFlags ? [ ],
  configureCache ? { },
  dependencies ? [ ],
  buildTargets ? [ ],
  installTargets ? [ [ "install" ] ],
  nativeBuildInputs ? [ ],
  patches ? [ ],
  autoreconf ? false,
  preConfigure ? "",
  postInstall ? "",
  requiredPaths ? [ ],
  sourceSubdir ? ".",
  meta ? { },
}:

let
  inherit (pkgs) lib;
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
    pkgs.autoconf
    pkgs.automake
    pkgs.libtool
    pkgs.pkg-config
  ]
  ++ nativeBuildInputs;

  configurePhase = ''
    runHook preConfigure

    export AR=${android.toolBin}/llvm-ar
    export CC=${android.clang}
    export CXX=${android.clang}++
    export LD=${android.toolBin}/ld.lld
    export NM=${android.toolBin}/llvm-nm
    export RANLIB=${android.toolBin}/llvm-ranlib
    export STRIP=${android.toolBin}/llvm-strip
    export CFLAGS="''${CFLAGS-} -fPIC"
    export CXXFLAGS="''${CXXFLAGS-} -fPIC"
    export LDFLAGS="''${LDFLAGS-} -Wl,-z,max-page-size=16384"
    export PKG_CONFIG_LIBDIR=${dependencyPkgConfigPath}
    export PKG_CONFIG_PATH=
    export PKG_CONFIG_SYSROOT_DIR=
    ${lib.concatStringsSep "\n" (
      lib.mapAttrsToList (name: value: "export ${name}=${lib.escapeShellArg value}") configureCache
    )}

    ${preConfigure}
    ${lib.optionalString autoreconf "autoreconf -fiv"}
    cd ${lib.escapeShellArg sourceSubdir}
    ./configure \
      --build=x86_64-unknown-linux-gnu \
      --host=${android.triple} \
      --prefix="$out" \
      --disable-shared \
      --enable-static \
      ${lib.escapeShellArgs configureFlags}

    runHook postConfigure
  '';

  buildPhase = ''
    runHook preBuild
    ${lib.optionalString (buildTargets == [ ]) ''make -j"$NIX_BUILD_CORES"''}
    ${lib.concatMapStringsSep "\n" (target: ''
      make -j"$NIX_BUILD_CORES" ${lib.escapeShellArgs target}
    '') buildTargets}
    runHook postBuild
  '';

  installPhase = ''
    runHook preInstall
    ${lib.concatMapStringsSep "\n" (target: "make ${lib.escapeShellArgs target}") installTargets}
    # Libtool installs a .la file next to every library and has no option to
    # skip it. Consumers link through pkg-config and CMake package files, so
    # this one step drops the .la files, as the packaging helpers of Fedora,
    # Gentoo and Debian do.
    if test -d "$out"; then
      find "$out" -type f -name '*.la' -delete
    fi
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
