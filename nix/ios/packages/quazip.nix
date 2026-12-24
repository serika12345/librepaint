{
  gnugrep,
  lib,
  mkIOSCMakePackage,
  packageSpec,
  qt6Packages,
  qt5compat-ios,
  qtbase-ios,
  qtXcrunShim,
  toolchain,
  zlib-ios,
}:

let
  quazip = qt6Packages.quazip;
  hostQt = qt6Packages.qtbase;

  staticArchives = [ "lib/libquazip1-qt6.a" ];
  requiredPaths = [
    "include/QuaZip-Qt6-1.5/quazip/quazip.h"
    "lib/cmake/QuaZip-Qt6-1.5/QuaZip-Qt6Config.cmake"
  ]
  ++ staticArchives
  ++ [
    "lib/pkgconfig/quazip1-qt6.pc"
    "nix-support/propagated-build-inputs"
  ];
in
mkIOSCMakePackage {
  pname = "quazip-ios";
  inherit (packageSpec) version;
  src = quazip.src;
  patches = [ ../patches/quazip-relocatable-pkgconfig.patch ];

  # QuaZip 1.5 still uses QTextCodec on Qt 6, so Core5Compat is a real
  # target dependency rather than a build-only compatibility aid.
  targetDependencies = [
    qtbase-ios
    qt5compat-ios
    zlib-ios
  ];

  appleSdkResolver = qtXcrunShim;
  cmakeToolchainFile = "${qtbase-ios}/lib/cmake/Qt6/qt.toolchain.cmake";
  enableFullAppleToolchain = true;
  tryCompileTargetType = null;
  nativeBuildInputs = [ gnugrep ];

  cmakeFlags = [
    "-DBUILD_SHARED_LIBS=OFF"
    "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=TRUE"
    "-DCMAKE_FIND_PACKAGE_TARGETS_GLOBAL=TRUE"
    "-DQT_ADDITIONAL_PACKAGES_PREFIX_PATH:STRING=${qt5compat-ios}"
    "-DQT_APPLE_SDK=iphoneos"
    "-DQT_HOST_PATH:PATH=${hostQt}"
    "-DQT_HOST_PATH_CMAKE_DIR:PATH=${hostQt}/lib/cmake"
    "-DQT_XCRUN:FILEPATH=${qtXcrunShim}/bin/xcrun"
    "-DZLIB_DIR:PATH=${zlib-ios}/lib/cmake/zlib"
    "-DQUAZIP_INSTALL=ON"
    "-DQUAZIP_USE_QT_ZLIB=OFF"
    "-DQUAZIP_FORCE_FETCH_LIBS=OFF"
    "-DQUAZIP_BZIP2_STDIO=ON"
    "-DZLIB_CONST=OFF"
  ]
  ++ packageSpec.cmake_args;

  inherit requiredPaths staticArchives;

  postConfigure = ''
    if grep -E '(^|[=;])(/usr/local|/opt/homebrew)(;|$)' CMakeCache.txt; then
      echo "error: QuaZip configure cache contains a host package prefix" >&2
      exit 1
    fi
  '';

  postInstallCheck = ''
    if find "$out" \( \
      -type d -name '*.framework' -o \
      -type f \( -name '*.dylib' -o -name '*.so' -o -name '*.so.*' \) \
    \) -print -quit | grep -q .; then
      echo "error: static-only QuaZip output contains a dynamic library" >&2
      exit 1
    fi
    for forbidden_dir in bin libexec share doc docs examples qztest tests; do
      if test -e "$out/$forbidden_dir"; then
        echo "error: library-only QuaZip output contains $forbidden_dir" >&2
        exit 1
      fi
    done

    archive="$out/lib/libquazip1-qt6.a"
    undefined_symbols="$(${toolchain.nm} -u "$archive")"
    if grep -Eq '(^|[[:space:]])_?BZ2_' <<<"$undefined_symbols"; then
      echo "error: no-BZip2 QuaZip output references BZip2" >&2
      exit 1
    fi
    if grep -R -a -l -F ${lib.escapeShellArg (toString quazip.src)} "$out"; then
      echo "error: QuaZip output contains its immutable source path" >&2
      exit 1
    fi

    cmake_dir="$out/lib/cmake/QuaZip-Qt6-1.5"
    pc="$out/lib/pkgconfig/quazip1-qt6.pc"
    grep -Fxq 'prefix=''${pcfiledir}/../..' "$pc"

    metadata_paths=("$cmake_dir" "$pc")
    for forbidden_path in \
      "$out" \
      "${quazip.src}" \
      "${qtbase-ios}" \
      "${qt5compat-ios}" \
      "${zlib-ios}" \
      "${hostQt}"; do
      if grep -R -a -l -F "$forbidden_path" "''${metadata_paths[@]}"; then
        echo "error: QuaZip installed metadata embeds a non-relocatable path: $forbidden_path" >&2
        exit 1
      fi
    done
  '';

  passthru = {
    iosQtAdditionalPackages = [ qt5compat-ios ];
  };

  meta = {
    description = "Static QuaZip built against the pinned Qt for Krita on iPadOS";
    inherit (quazip.meta) license;
  };
}
