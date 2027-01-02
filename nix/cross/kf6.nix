# The KDE Frameworks that LibrePaint links on Android and iPadOS. `extra`
# holds the arguments that one platform adds, see `recipe` in default.nix, and
# `platformFlags` the CMake flags that it adds to every framework.
{
  cross,
  extra,
  hostTooling,
  libintl,
  pkgs,
  platformFlags,
  qtbase,
  qtdeclarative,
  zlib,
}:

let
  framework =
    name:
    {
      dependencies ? [ ],
      cmakeFlags ? [ ],
    }:
    cross.recipe extra cross.mkCMakePackage name pkgs.kdePackages.${name} {
      dependencies = [ qtbase ] ++ dependencies;
      nativeBuildInputs = [
        pkgs.gettext
        pkgs.python3
      ];
      cmakeFlags =
        cross.platform.qtFlags qtbase
        ++ [
          "-DBUILD_DESIGNERPLUGIN=OFF"
          "-DBUILD_PYTHON_BINDINGS=OFF"
          "-DBUILD_SHARED_LIBS=${cross.platform.sharedLibraries}"
          "-DECM_DIR=${pkgs.kdePackages.extra-cmake-modules}/share/ECM/cmake"
          "-DKDE_INSTALL_LIBDIR=lib"
          "-DKF6_HOST_TOOLING=${hostTooling}"
          "-DKF_IGNORE_PLATFORM_CHECK=ON"
          "-DQt6LinguistTools_DIR=${pkgs.qt6.qttools}/lib/cmake/Qt6LinguistTools"
          # KI18n builds its QML module and, where it is static, makes every
          # framework that links it find Qt Qml.  ECMQmlModule looks up Qml as
          # a component of the target Qt, which lives in its own prefix, and Qt
          # Qml requires the QML tools of the build host.
          "-DQT_ADDITIONAL_PACKAGES_PREFIX_PATH=${qtdeclarative}"
          "-DQt6QmlTools_DIR=${pkgs.qt6.qtdeclarative}/lib/cmake/Qt6QmlTools"
        ]
        ++ platformFlags
        ++ cmakeFlags;
    };
in
rec {
  kconfig = framework "kconfig" {
    cmakeFlags = [
      "-DKCONFIG_USE_QML=OFF"
      "-DUSE_DBUS=OFF"
    ];
  };
  kwidgetsaddons = framework "kwidgetsaddons" { };
  kcodecs = framework "kcodecs" { };
  kcompletion = framework "kcompletion" {
    dependencies = [
      kcodecs
      kconfig
      kwidgetsaddons
    ];
  };
  kcoreaddons = framework "kcoreaddons" {
    cmakeFlags = [
      "-DENABLE_INOTIFY=OFF"
      "-DENABLE_PCH=OFF"
      "-DKCOREADDONS_USE_QML=OFF"
      "-DUSE_DBUS=OFF"
    ];
  };
  kguiaddons = framework "kguiaddons" {
    cmakeFlags = [
      "-DBUILD_GEO_SCHEME_HANDLER=OFF"
      "-DUSE_DBUS=OFF"
    ];
  };
  # The macros that KF6I18n installs run Python from the consumer's PATH.
  # Qt QML builds ktranscript, through which the catalogs of some languages
  # choose word forms with scripts, as in the desktop packages.
  ki18n = framework "ki18n" {
    dependencies = [
      libintl
      qtdeclarative
    ];
    cmakeFlags = [
      "-DFALLBACK_KI18N_PYTHON_EXECUTABLE=python3"
      "-DKI18N_EMBEDDED_ISO_CODES_CACHE=OFF"
    ];
  };
  kitemviews = framework "kitemviews" { };
  # The .kra and .ora readers of KImageFormats open ZIP archives, which need
  # zlib only.
  karchive = framework "karchive" {
    dependencies = [ zlib ];
    cmakeFlags = [
      "-DWITH_BZIP2=OFF"
      "-DWITH_LIBLZMA=OFF"
      "-DWITH_LIBZSTD=OFF"
      "-DWITH_OPENSSL=OFF"
    ];
  };
  # The Qt image format plugins that the desktop packages carry, with the
  # formats that nix/kimageformats.nix leaves out of the desktop build also
  # left out here.
  kimageformats = framework "kimageformats" {
    dependencies = [ karchive ];
    cmakeFlags = [
      "-DCMAKE_DISABLE_FIND_PACKAGE_LibRaw=ON"
      "-DCMAKE_DISABLE_FIND_PACKAGE_OpenEXR=ON"
      "-DCMAKE_DISABLE_FIND_PACKAGE_libavif=ON"
      "-DKIMAGEFORMATS_HEIF=OFF"
      "-DKIMAGEFORMATS_JXL=OFF"
    ];
  };
  kcolorscheme = framework "kcolorscheme" {
    dependencies = [
      kconfig
      kguiaddons
      ki18n
    ];
  };
}
