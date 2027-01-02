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
  # The bundle ships and links one FFmpeg, limited to the codec allowlist of
  # nix/ffmpeg/codec-allowlist.json; MLT is built against it.
  ffmpeg = pkgs.callPackage ../ffmpeg/desktop.nix { };
  mlt = pkgs.callPackage ../mlt-desktop.nix { inherit ffmpeg; };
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
    "-DKDE_INSTALL_QMLDIR=lib/qt-6/qml"
    "-DKRITA_MACOS_USE_XCODE_TOOLS=OFF"
    "-DKRITA_REQUIRE_DISTRIBUTION_FEATURES=ON"
    # The official Krita packages bundle the Breeze color schemes.
    "-DFOUNDATION_BUILD=ON"
    "-DMACOS_MINIMUM_VERSION=${deploymentTarget}"
  ];

  librepaintUnwrapped = pkgs.stdenv.mkDerivation {
    pname = "librepaint-macos-unwrapped";
    version = import ../version.nix;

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
      "-DBUILD_TESTING=OFF"
    ]
    ++ productCmakeFlags;

    # The incremental build configures with the same product flags and the
    # same build type; the development shell writes them to a file.
    passthru.productCmakeFlags = productCmakeFlags ++ [ "-DCMAKE_BUILD_TYPE=RelWithDebInfo" ];

    preConfigure = ''
      buildPrefix=/build/librepaint
      export NIX_CFLAGS_COMPILE="''${NIX_CFLAGS_COMPILE-} -ffile-prefix-map=$NIX_BUILD_TOP=$buildPrefix -fmacro-prefix-map=$NIX_BUILD_TOP=$buildPrefix -fdebug-prefix-map=$NIX_BUILD_TOP=$buildPrefix"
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
      frameworks
      ffmpeg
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
