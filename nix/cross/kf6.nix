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
  ki18n = framework "ki18n" {
    dependencies = [ libintl ];
    cmakeFlags = [
      "-DBUILD_WITH_QML=OFF"
      "-DFALLBACK_KI18N_PYTHON_EXECUTABLE=python3"
      "-DKI18N_EMBEDDED_ISO_CODES_CACHE=OFF"
    ];
  };
  kitemviews = framework "kitemviews" { };
  kcolorscheme = framework "kcolorscheme" {
    dependencies = [
      kconfig
      kguiaddons
      ki18n
    ];
  };
}
