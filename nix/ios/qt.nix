# The static Qt modules of the iPadOS application.
{
  cross,
  dependencies,
  pkgs,
}:

let
  inherit (pkgs) lib;
  features = value: map (feature: "-DFEATURE_${feature}=${value}");
  module =
    name: args:
    cross.recipe { } cross.mkCMakePackage name pkgs.qt6.${name} (
      args
      // {
        cmakeFlags =
          lib.optionals (name != "qtbase") (cross.platform.qtFlags qtbase)
          ++ [
            "-DBUILD_SHARED_LIBS=OFF"
            "-DFEATURE_pkg_config=OFF"
            "-DQT_BUILD_EXAMPLES=OFF"
            "-DQT_BUILD_TOOLS_BY_DEFAULT=OFF"
            "-DQT_GENERATE_SBOM=OFF"
            "-DQT_QMAKE_TARGET_MKSPEC=macx-ios-clang"
            # The modules live in separate prefixes and are consumed through
            # CMake, so qmake's single-prefix .pri and .prl files are left out.
            "-DQT_NO_QMAKE_SUPPORT_FILES=ON"
          ]
          ++ args.cmakeFlags or [ ];
      }
    );

  qtbase = module "qtbase" {
    # The first two fix crashes that the application cannot avoid: the iOS
    # accessibility bridge reads an object that Qt is destroying, and UIKit
    # asks QShortcutMap for key commands while a native picker holds the
    # focus, so Qt has no focus object.  The other two make the build of each
    # module in its own prefix possible; they change no run-time behavior.
    patches = [
      ./patches/qtbase-accessibility-destroyed-objects.patch
      ./patches/qtbase-shortcutmap-null-focus-object.patch
      ./patches/qtbase-relocatable-source-tree.patch
      ./patches/qtbase-optional-qmake-support-files.patch
    ];
    dependencies = with dependencies; [
      zlib
      libpng
      freetype
      harfbuzz
    ];
    cmakeFlags = [
      "-DCMAKE_TRY_COMPILE_TARGET_TYPE=EXECUTABLE"
      "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=TRUE"
      "-DCMAKE_FIND_PACKAGE_TARGETS_GLOBAL=ON"
      "-DQT_APPLE_SDK=iphoneos"
      "-DQT_HOST_PATH=${pkgs.qt6.qtbase}"
      "-DQT_BUILD_TOOLS_WHEN_CROSSCOMPILING=OFF"
      "-DQT_FORCE_BUILD_TOOLS=OFF"
      "-DINPUT_doubleconversion=qt"
      "-DINPUT_freetype=system"
      "-DINPUT_harfbuzz=system"
      "-DINPUT_libb2=qt"
      "-DINPUT_libjpeg=qt"
      "-DINPUT_libmd4c=qt"
      "-DINPUT_libpng=system"
      "-DINPUT_pcre=qt"
      "-DINPUT_sqlite=qt"
    ]
    ++ features "ON" [
      "appstore_compliant"
      "concurrent"
      "cssparser"
      "doubleconversion"
      "freetype"
      "gui"
      "harfbuzz"
      "imageformatplugin"
      "imageformat_jpeg"
      "imageformat_png"
      "jpeg"
      "metal"
      "network"
      "opengl"
      "opengles2"
      "opengles3"
      "pcre2"
      "png"
      "qmake"
      "securetransport"
      "sql"
      "sql_sqlite"
      "ssl"
      "static"
      "system_freetype"
      "system_harfbuzz"
      "system_png"
      "system_zlib"
      "textmarkdownreader"
      "testlib"
      "tuiotouch"
      "widgets"
      "xml"
      "xmlstreamreader"
    ]
    ++ features "OFF" [
      "brotli"
      "cups"
      "dbus"
      "dbus_linked"
      "dtls"
      "egl"
      "fontconfig"
      "force_bundled_libs"
      "force_system_libs"
      "framework"
      "glib"
      "icu"
      "libproxy"
      "ocsp"
      "opengl_desktop"
      "opengles31"
      "opengles32"
      "openssl"
      "openssl_hash"
      "openssl_linked"
      "openssl_runtime"
      "printer"
      "printdialog"
      "printsupport"
      "printpreviewdialog"
      "printpreviewwidget"
      "process"
      "sctp"
      "shared"
      "sql_db2"
      "sql_ibase"
      "sql_mimer"
      "sql_mysql"
      "sql_oci"
      "sql_odbc"
      "sql_psql"
      "system_doubleconversion"
      "system_jpeg"
      "system_libb2"
      "system_pcre2"
      "system_sqlite"
      "system_textmarkdownreader"
      "vulkan"
      "zstd"
    ];
  };
in
{
  inherit qtbase;

  qtsvg = module "qtsvg" {
    dependencies = [
      qtbase
      dependencies.zlib
    ];
  };

  # The image formats of Qt Image Formats, which the desktop packages carry;
  # QImageReader reads TIFF and WebP patterns through them.
  qtimageformats = module "qtimageformats" {
    dependencies = [
      qtbase
      dependencies.libtiff
      dependencies.libwebp
      dependencies.zlib
    ];
    # The package configuration of libtiff defines TIFF::tiff, while Qt links
    # TIFF::TIFF of CMake's FindTIFF module.
    cmakeFlags = [
      "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=FALSE"
    ]
    ++ features "ON" [
      "system_tiff"
      "system_webp"
      "tiff"
      "webp"
    ]
    ++ features "OFF" [
      "jasper"
      "mng"
    ];
  };

  qt5compat = module "qt5compat" {
    dependencies = [ qtbase ];
    cmakeFlags =
      features "ON" [
        "big_codecs"
        "codecs"
        "textcodec"
      ]
      ++ features "OFF" [ "iconv" ];
  };

  qtdeclarative = module "qtdeclarative" {
    dependencies = [
      qtbase
      dependencies.zlib
    ];
    nativeBuildInputs = [ pkgs.python3 ];
    cmakeFlags = [
      # Qt Quick Test and the test helper archives build only with Qt Test;
      # one helper records its build directory.
      "-DCMAKE_DISABLE_FIND_PACKAGE_Qt6Test=TRUE"
      "-DPython_EXECUTABLE=${pkgs.python3}/bin/python3"
      # The shader, QML compiler and type registration tools run on the build
      # host. The target libraries need no Qt Shader Tools library.
      "-DQt6QmlTools_DIR=${pkgs.qt6.qtdeclarative}/lib/cmake/Qt6QmlTools"
      "-DQt6QuickTools_DIR=${pkgs.qt6.qtdeclarative}/lib/cmake/Qt6QuickTools"
      "-DQt6ShaderToolsTools_DIR=${pkgs.qt6.qtshadertools}/lib/cmake/Qt6ShaderToolsTools"
    ]
    ++ features "ON" [
      "quickcontrols2_basic"
      "quickcontrols2_fusion"
    ]
    ++ features "OFF" [
      "qml_debug"
      "qml_designsupport"
      "qml_jit"
      "qml_labs"
      "qml_preview"
      "qml_profiler"
      "qml_xmllistmodel"
      "qmlcontextpropertydump"
      "quick_designer"
      "quick_dialogs"
      "quick_particles"
      "quick_vectorimage"
      "quickcontrols2_fluentwinui3"
      "quickcontrols2_imagine"
      "quickcontrols2_ios"
      "quickcontrols2_material"
      "quickcontrols2_stylekit"
      "quickcontrols2_universal"
      "quickshapes_designhelpers"
    ];
  };
}
