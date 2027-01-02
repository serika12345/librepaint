{
  gettext,
  gmicQtSource,
  kcodecs-ios,
  kcolorscheme-ios,
  kcompletion-ios,
  kconfig-ios,
  kcoreaddons-ios,
  kfHostTooling,
  kguiaddons-ios,
  ki18n-ios,
  kitemviews-ios,
  kritaSource,
  kwidgetsaddons-ios,
  lib,
  cross,
  pkgs,
  python,
  qt5compat-ios,
  qtXcrunShim,
  qtbase-ios,
  qt6Packages,
  qtdeclarative-ios,
  qtsvg-ios,
  qtimageformats-ios,
  kimageformats-ios,
  karchive-ios,
  quazip-ios,
  zlib-ios,
  expat-ios,
  libpng-ios,
  freetype-ios,
  harfbuzz-ios,
  fontconfig-ios,
  lcms2-ios,
  libdeflate-ios,
  eigen-ios,
  xsimd-ios,
  libunibreak-ios,
  libjpeg-turbo-ios,
  json-c-ios,
  libwebp-ios,
  libtiff-ios,
  libmypaint-ios,
  openjpeg-ios,
  imath-ios,
  openexr-ios,
  exiv2-ios,
  boost-ios,
  immer-ios,
  zug-ios,
  lager-ios,
  libintl-ios,
  fribidi-ios,
  giflib-ios,
  gsl-ios,
  fftw-ios,
  kseexpr-ios,
  ffmpeg-ios,
  sdl2-ios,
  mlt-ios,
  libheif-ios,
  libjxl-ios,
  libkdcraw-ios,
  opencolorio-ios,
  poppler-ios,
}:

let
  hostEcm = kfHostTooling.hostEcm;
  hostQt = kfHostTooling.hostQt;
  hostQtTools = kfHostTooling.hostQtTools;
  kf6HostTooling = kfHostTooling.kf6HostTooling;

  targetDependencies = [
    zlib-ios
    libdeflate-ios
    expat-ios
    libpng-ios
    freetype-ios
    harfbuzz-ios
    fontconfig-ios
    lcms2-ios
    eigen-ios
    xsimd-ios
    libunibreak-ios
    libjpeg-turbo-ios
    json-c-ios
    libwebp-ios
    libtiff-ios
    libmypaint-ios
    openjpeg-ios
    imath-ios
    openexr-ios
    exiv2-ios
    boost-ios
    immer-ios
    zug-ios
    lager-ios
    libintl-ios
    fribidi-ios
    giflib-ios
    gsl-ios
    fftw-ios
    libheif-ios
    libjxl-ios
    libkdcraw-ios
    opencolorio-ios
    poppler-ios
    kseexpr-ios
    ffmpeg-ios
    sdl2-ios
    mlt-ios
    qtbase-ios
    qtsvg-ios
    qtimageformats-ios
    kimageformats-ios
    karchive-ios
    qt5compat-ios
    qtdeclarative-ios
    quazip-ios
    kconfig-ios
    kwidgetsaddons-ios
    kcodecs-ios
    kcompletion-ios
    kcoreaddons-ios
    kguiaddons-ios
    ki18n-ios
    kitemviews-ios
    kcolorscheme-ios
    python.python
    python.pyqt6
    python.pyqt6Sip
  ];
in
cross.mkCMakePackage {
  pname = "krita-ios-app";
  version = import ../version.nix;
  src = kritaSource;

  dependencies = targetDependencies;
  nativeBuildInputs = [
    gettext
    python.hostPython
  ];

  ninjaFlags = [
    "krita"
    "pofiles"
  ];
  # The script installs LibrePaint.app with its data in LibrePaint.app/share;
  # packaging/ios/scripts/deploy-altstore.sh runs the same script.
  # nix/ios/ipa.nix inspects the installed application.
  installPhase = ''
    cmake -DCMAKE_INSTALL_PREFIX="$out" -P ios-app-install.cmake
  '';

  cmakeFlags = cross.platform.qtFlags qtbase-ios ++ [
    "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=FALSE"
    "-DLIBREPAINT_CHANNEL:STRING=release"
    "-DBUILD_WITH_QT6:BOOL=ON"
    "-DCMAKE_DISABLE_FIND_PACKAGE_Qt6WaylandClient:BOOL=TRUE"
    "-DCMAKE_FIND_PACKAGE_TARGETS_GLOBAL:BOOL=ON"
    "-DCMAKE_FIND_USE_PACKAGE_REGISTRY:BOOL=OFF"
    "-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY:BOOL=OFF"
    "-DCMAKE_IGNORE_PREFIX_PATH:STRING=/opt/homebrew;/usr/local"
    "-DECM_DIR:PATH=${hostEcm}/share/ECM/cmake"
    "-DGETTEXT_MSGFMT_EXECUTABLE:FILEPATH=${gettext}/bin/msgfmt"
    "-DGETTEXT_MSGMERGE_EXECUTABLE:FILEPATH=${gettext}/bin/msgmerge"
    "-DKF6_HOST_TOOLING:PATH=${kf6HostTooling}"
    "-DKF_IGNORE_PLATFORM_CHECK:BOOL=ON"
    "-DKRITA_ENABLE_PCH:BOOL=OFF"
    "-DKRITA_IOS_PLATFORM:STRING=DEVICE"
    "-DKRITA_REQUIRE_DISTRIBUTION_FEATURES:BOOL=ON"
    # The desktop packages bundle the Breeze color schemes.
    "-DFOUNDATION_BUILD:BOOL=ON"
    "-DLIBREPAINT_GMIC_SOURCE_DIR:PATH=${gmicQtSource}"
    # FindPyQt6 and the generator of the krita module run the interpreter of
    # the build machine; the application links the static interpreter.
    "-DPython3_EXECUTABLE:FILEPATH=${python.hostPython}/bin/python3"
    "-DPython_EXECUTABLE:FILEPATH=${python.hostPython}/bin/python3"
    "-DPython_INCLUDE_DIR:PATH=${python.python}/include/${python.pythonDirectory}"
    "-DPython_LIBRARY:FILEPATH=${python.python}/lib/lib${python.pythonDirectory}.a"
    "-DLIBREPAINT_QT_TRANSLATIONS_DIR:PATH=${
      import ../qt-translations.nix { buildPkgs = pkgs; }
    }/translations"
    "-DQT_HOST_PATH_CMAKE_DIR:PATH=${hostQt}/lib/cmake"
    "-DQT_XCRUN:FILEPATH=${qtXcrunShim}/bin/xcrun"
    "-DQuaZip-Qt6_DIR:PATH=${quazip-ios}/lib/cmake/QuaZip-Qt6-1.5"
    "-DQt6Core5Compat_DIR:PATH=${qt5compat-ios}/lib/cmake/Qt6Core5Compat"
    "-DQt6LinguistTools_DIR:PATH=${hostQtTools}/lib/cmake/Qt6LinguistTools"
    "-DQt6QmlTools_DIR:PATH=${qt6Packages.qtdeclarative}/lib/cmake/Qt6QmlTools"
    "-DQt6QuickTools_DIR:PATH=${qt6Packages.qtdeclarative}/lib/cmake/Qt6QuickTools"
    "-DQt6Svg_DIR:PATH=${qtsvg-ios}/lib/cmake/Qt6Svg"
    "-DQt6SvgWidgets_DIR:PATH=${qtsvg-ios}/lib/cmake/Qt6SvgWidgets"
    "-DKRITA_IOS_QT_IMAGE_FORMATS_DIR:PATH=${qtimageformats-ios}"
    "-DKRITA_IOS_KIMAGEFORMATS_DIR:PATH=${kimageformats-ios}"
  ];

  passthru = {
    appBundleName = "LibrePaint.app";
    executableName = "LibrePaint";
  };

  meta = {
    description = "Unsigned LibrePaint application bundle for arm64 iOS and iPadOS";
    license = lib.licenses.gpl3Plus;
  };
}
