{
  pkgs,
  source,
  frameworks,
  kseexpr,
  pythonPackages,
  pythonRuntime,
}:

let
  inherit (pkgs) lib;
  qt = pkgs.qt6Packages;
  runtimePyQt = pythonRuntime.runtimePyQt;
  # Stock packages come from the binary cache. nixpkgs pins MLT to ffmpeg_8,
  # which the bundle also ships as the ffmpeg executables, so the bundle
  # carries one FFmpeg.
  ffmpeg = pkgs.ffmpeg_8;
  frei0r = pkgs.frei0r;
  mlt = qt.mlt;
  nativeBuildInputs = [
    pkgs.cmake
    pkgs.gettext
    pkgs.ninja
    pkgs.pkg-config
    pythonPackages.sip
    pkgs.kdePackages.extra-cmake-modules
    qt.qttools
    qt.wrapQtAppsHook
  ];
  buildInputs = [
    pkgs.boost
    pkgs.eigen_5
    pkgs.exiv2
    ffmpeg
    pkgs.fftw
    pkgs.fontconfig
    frei0r
    pkgs.freetype
    pkgs.fribidi
    pkgs.giflib
    pkgs.gsl
    pkgs.harfbuzz
    pkgs.immer
    pkgs.lager
    pkgs.lcms2
    pkgs.libheif
    pkgs.libjpeg_turbo
    pkgs.libjxl
    pkgs.libmypaint
    pkgs.libpng
    pkgs.libraw
    pkgs.libtiff
    pkgs.libunibreak
    pkgs.libwebp
    pkgs.opencolorio
    pkgs.openexr
    pkgs.openjpeg
    pkgs.SDL2
    pkgs.sqlite
    pkgs.xsimd
    pkgs.zlib
    pkgs.zug
    runtimePyQt
    kseexpr
    mlt
    qt.poppler
    qt.qt5compat
    qt.qtbase
    qt.qtdeclarative
    qt.qtsvg
    qt.quazip
    frameworks.kcodecs
    frameworks.kcolorscheme
    frameworks.kcompletion
    frameworks.kconfig
    frameworks.kcoreaddons
    frameworks.kguiaddons
    frameworks.ki18n
    frameworks.kitemviews
    frameworks.libkdcraw
    frameworks.kwidgetsaddons
  ];
  deploymentTarget = pkgs.stdenv.hostPlatform.darwinMinVersion;
  pythonPath = pythonPackages.makePythonPath [
    pythonPackages.setuptools
    pythonPackages.sip
  ];

  productCmakeFlags = [
    "-DBUILD_KRITA_QT_DESIGNER_PLUGINS=OFF"
    "-DBUILD_WITH_QT6=ON"
    "-DCMAKE_DISABLE_FIND_PACKAGE_Qt6WaylandClient=TRUE"
    "-DCMAKE_OSX_DEPLOYMENT_TARGET=${deploymentTarget}"
    "-DCMAKE_REQUIRE_FIND_PACKAGE_Mlt7=TRUE"
    "-DCMAKE_REQUIRE_FIND_PACKAGE_PyQt6=TRUE"
    "-DCMAKE_REQUIRE_FIND_PACKAGE_PythonLibrary=TRUE"
    "-DCMAKE_REQUIRE_FIND_PACKAGE_SIP=TRUE"
    "-DCMAKE_REQUIRE_FIND_PACKAGE_SQLite3=TRUE"
    "-DKDE_INSTALL_QMLDIR=lib/qt-6/qml"
    "-DKRITA_MACOS_USE_XCODE_TOOLS=OFF"
    "-DMACOS_MINIMUM_VERSION=${deploymentTarget}"
  ];

  librepaintUnwrapped = pkgs.stdenv.mkDerivation {
    pname = "librepaint-macos-unwrapped";
    version = "1.1.0";

    src = source;
    strictDeps = true;
    # The bundle derivation wraps the launcher and adds the runtime links, so an
    # edit to the bundle does not recompile the application.
    dontWrapQtApps = true;

    inherit nativeBuildInputs buildInputs;

    # The SIP helpers of cmake/modules pass PYTHONPATH to the binding
    # generators, as the development shell does.
    PYTHONPATH = pythonPath;

    cmakeBuildType = "RelWithDebInfo";
    cmakeFlags = [
      "-DLIBREPAINT_CHANNEL:STRING=release"
      # The launch guard of main.cc names a fixed path instead of Nix's
      # temporary build directory, so the shipped binary does not depend on it.
      "-DKRITA_BUILD_DIR:STRING=/build/librepaint"
      "-DBUILD_TESTING=OFF"
    ]
    ++ productCmakeFlags;

    # The incremental build configures with the same product flags and the
    # same build type; the development shell writes them to a file.
    passthru.productCmakeFlags = productCmakeFlags ++ [ "-DCMAKE_BUILD_TYPE=RelWithDebInfo" ];

    preConfigure = ''
      if "$CC" --version | grep -q Apple; then
        echo "The macOS recipe requires the nixpkgs LLVM toolchain." >&2
        exit 1
      fi

      buildPrefix=/build/librepaint
      export NIX_CFLAGS_COMPILE="''${NIX_CFLAGS_COMPILE-} -ffile-prefix-map=$NIX_BUILD_TOP=$buildPrefix -fmacro-prefix-map=$NIX_BUILD_TOP=$buildPrefix -fdebug-prefix-map=$NIX_BUILD_TOP=$buildPrefix"
    '';

    postInstall = ''
      app="$out/bin/LibrePaint.app"
      ${pkgs.python3}/bin/python3 - "$app/Contents/Info.plist" <<'PY'
      import plistlib
      import sys

      with open(sys.argv[1], "rb") as handle:
          info = plistlib.load(handle)

      expected = {
          "CFBundleDisplayName": "LibrePaint",
          "CFBundleExecutable": "LibrePaint",
          "CFBundleIdentifier": "local.librepaint.macos",
          "CFBundleName": "LibrePaint",
      }
      for key, value in expected.items():
          actual = info.get(key)
          if actual != value:
              raise SystemExit(f"{key} is {actual!r}; expected {value!r}")
      PY
    '';

    postFixup = ''
      if grep -r -a -F -q "$NIX_BUILD_TOP" "$out"; then
        echo "Nix build root embedded in the macOS output:" >&2
        grep -r -a -F -l "$NIX_BUILD_TOP" "$out" >&2
        exit 1
      fi
    '';

    enableParallelBuilding = true;

    passthru.macosDependencyMembers = nativeBuildInputs ++ buildInputs ++ [ pythonRuntime ];

    meta = {
      description = "LibrePaint digital painting application for macOS";
      homepage = "https://github.com/serika12345/librepaint";
      license = lib.licenses.gpl3Only;
      mainProgram = "LibrePaint.app/Contents/MacOS/LibrePaint";
      platforms = [ "aarch64-darwin" ];
    };
  };

  # As on Linux, G'MIC builds against this application and keeps the nixpkgs
  # recipe. clang needs the OpenMP runtime as a separate input.
  librepaintGmic =
    (pkgs.krita-plugin-gmic.override {
      krita-unwrapped = librepaintUnwrapped;
      kdePackages = pkgs.kdePackages // {
        inherit (frameworks) kcoreaddons;
      };
    }).overrideAttrs
      (old: {
        buildInputs = old.buildInputs ++ [ pkgs.llvmPackages.openmp ];
      });

  bundleTools = import ./bundle-tools.nix {
    inherit
      pkgs
      ffmpeg
      frei0r
      mlt
      pythonRuntime
      ;
    inherit (librepaintUnwrapped) buildInputs;
    gmicPlugin = librepaintGmic;
    pythonSearchPath = lib.makeSearchPath pythonPackages.python.sitePackages [
      runtimePyQt
      pythonPackages."pyqt6-sip"
    ];
  };

  # The assembly is a derivation of its own, so an edit to it does not
  # recompile the application.
  librepaint =
    pkgs.runCommand "librepaint-macos-${librepaintUnwrapped.version}"
      {
        inherit (librepaintUnwrapped) meta;
        passthru = {
          inherit bundleTools librepaintGmic librepaintUnwrapped;
          inherit (librepaintUnwrapped) macosDependencyMembers;
        };
      }
      ''
        ${bundleTools}/bin/librepaint-macos-assemble-app \
          ${librepaintUnwrapped} ${librepaintGmic} "$out"
      '';
in
{
  inherit
    bundleTools
    librepaint
    librepaintGmic
    librepaintUnwrapped
    ;
}
