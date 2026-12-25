{
  gettext,
  gnugrep,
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
  mkIOSCMakePackage,
  pkg-config,
  python3,
  qt5compat-ios,
  qtXcrunShim,
  qtbase-ios,
  qt6Packages,
  qtdeclarative-ios,
  qtsvg-ios,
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
  librePaintVersion = "1.1.0";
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
  ];
in
mkIOSCMakePackage {
  pname = "krita-ios-app";
  version = librePaintVersion;
  src = kritaSource;

  inherit targetDependencies;

  appleSdkResolver = qtXcrunShim;
  cmakeToolchainFile = "${qtbase-ios}/lib/cmake/Qt6/qt.toolchain.cmake";
  enableFullAppleToolchain = true;
  enableTargetPkgConfig = true;
  tryCompileTargetType = null;

  nativeBuildInputs = [
    gettext
    gnugrep
    pkg-config
    python3
  ];

  buildTargets = [
    "krita"
    "pofiles"
  ];
  # The script installs LibrePaint.app with its data in LibrePaint.app/share;
  # packaging/ios/scripts/deploy-altstore.sh runs the same script.
  # nix/ios/app-inspection.nix inspects the installed application.
  installScripts = [ "ios-app-install.cmake" ];

  cmakeFlags = [
    "-DLIBREPAINT_CHANNEL:STRING=release"
    "-DBUILD_TESTING:BOOL=OFF"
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
    "-DLIBREPAINT_VERSION_STRING:STRING=${librePaintVersion}"
    "-DKRITA_IOS_BUILD_QML_MODULES:BOOL=ON"
    "-DKRITA_IOS_BUILD_PLUGINS:BOOL=ON"
    "-DKRITA_IOS_PLATFORM:STRING=DEVICE"
    "-DKRITA_IOS_PLUGIN_BASIC_TOOLS:BOOL=ON"
    "-DKRITA_IOS_PLUGIN_CODEC_IMPEX:BOOL=ON"
    "-DKRITA_IOS_PLUGIN_DEFAULT_PAINTOPS:BOOL=ON"
    "-DKRITA_IOS_PLUGIN_MYPAINT:BOOL=ON"
    "-DKRITA_IOS_PLUGIN_OPTIONAL_IMPEX:BOOL=ON"
    "-DKRITA_IOS_PLUGIN_SEEXPR_GENERATOR:BOOL=ON"
    "-DKRITA_IOS_PLUGIN_TOUCH_UI:BOOL=ON"
    "-DKRITA_IOS_PLUGIN_JPEG:BOOL=ON"
    "-DKRITA_IOS_PLUGIN_KRA:BOOL=ON"
    "-DKRITA_IOS_PLUGIN_LAYER_DOCKER:BOOL=ON"
    "-DKRITA_IOS_PLUGIN_LCMS_ENGINE:BOOL=ON"
    "-DKRITA_IOS_PLUGIN_ORA:BOOL=ON"
    "-DKRITA_IOS_PLUGIN_PNG:BOOL=ON"
    "-DPython3_EXECUTABLE:FILEPATH=${python3}/bin/python3"
    "-DPython_EXECUTABLE:FILEPATH=${python3}/bin/python3"
    "-DQT_APPLE_SDK:STRING=iphoneos"
    "-DQT_HOST_PATH:PATH=${hostQt}"
    "-DQT_HOST_PATH_CMAKE_DIR:PATH=${hostQt}/lib/cmake"
    "-DQT_XCRUN:FILEPATH=${qtXcrunShim}/bin/xcrun"
    "-DQuaZip-Qt6_DIR:PATH=${quazip-ios}/lib/cmake/QuaZip-Qt6-1.5"
    "-DQt6Core5Compat_DIR:PATH=${qt5compat-ios}/lib/cmake/Qt6Core5Compat"
    "-DQt6LinguistTools_DIR:PATH=${hostQtTools}/lib/cmake/Qt6LinguistTools"
    "-DQt6QmlTools_DIR:PATH=${qt6Packages.qtdeclarative}/lib/cmake/Qt6QmlTools"
    "-DQt6QuickTools_DIR:PATH=${qt6Packages.qtdeclarative}/lib/cmake/Qt6QuickTools"
    "-DQt6Svg_DIR:PATH=${qtsvg-ios}/lib/cmake/Qt6Svg"
    "-DQt6SvgWidgets_DIR:PATH=${qtsvg-ios}/lib/cmake/Qt6SvgWidgets"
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
