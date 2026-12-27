# The static libraries of the iPadOS application: the additions to the shared
# recipes of nix/cross and the libraries that only iPadOS builds.
{
  cross,
  kf6HostTooling,
  pkgs,
}:

let
  inherit (pkgs) lib;
  cmake = cross.recipe { } cross.mkCMakePackage;
  autotools = cross.recipe { } cross.mkAutotoolsPackage;
  meson = cross.recipe { } cross.mkMesonPackage;
  ecmFlag = "-DECM_DIR=${pkgs.kdePackages.extra-cmake-modules}/share/ECM/cmake";

  shared = import ../cross/dependencies.nix {
    inherit cross pkgs;
    inherit (qt) qt5compat qtbase;
    extra = {
      # The static-library try_compile classifies the SDK iconv as part of the
      # C library, although iOS executables link it from libiconv. Naming the
      # library makes Exiv2 link Iconv::Iconv, write -liconv into exiv2.pc and
      # resolve Iconv in its package configuration.
      exiv2 = {
        patches = [ ./patches/exiv2-relocatable-pkg-config.patch ];
        cmakeFlags = [
          "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=TRUE"
          "-DIconv_LIBRARY:STRING=iconv"
        ];
      };
      fontconfig = {
        patches = [ ./patches/fontconfig-autotools-fixes.patch ];
        configureFlags = [
          "--with-default-fonts=/System/Library/Fonts"
          "--with-add-fonts=/System/Library/Fonts"
        ];
      };
      freetype = {
        patches = [ ./patches/freetype-config-find-dependencies.patch ];
        cmakeFlags = [ "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=TRUE" ];
      };
      glib = {
        dependencies = [ libintl ];
        # Meson runs lipo from PATH on the static libraries that it finds.
        nativeBuildInputs = [ pkgs.cctools ];
        preConfigure = ''
          export LDFLAGS="$LDFLAGS -liconv -framework CoreFoundation"
        '';
      };
      # The patch links Freetype::Freetype and the frameworks by name and
      # installs a package configuration that resolves Threads and FreeType.
      # HarfBuzz does not infer HB_IOS from CMAKE_SYSTEM_NAME, and it reads
      # CMAKE_INSTALL_INCLUDEDIR before it includes GNUInstallDirs.
      harfbuzz = {
        patches = [ ./patches/harfbuzz-cmake-package-dependencies.patch ];
        cmakeFlags = [
          "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=TRUE"
          "-DCMAKE_INSTALL_INCLUDEDIR=include"
          "-DHB_IOS=ON"
          "-DHB_HAVE_CORETEXT=ON"
          "-DHB_BUILD_GPU=OFF"
        ];
      };
      lcms2.patches = [
        ./patches/lcms2-no-libm-on-apple.patch
        ./patches/lcms2-config-find-threads.patch
      ];
      quazip.patches = [ ./patches/quazip-relocatable-pkgconfig.patch ];
      kseexpr = {
        patches = [ ./patches/kseexpr-static-libraries.patch ];
        dependencies = [ frameworks.ki18n ];
      };
      ffmpeg = {
        platformFlags = [
          "--target-os=darwin"
          "--arch=arm64"
          "--disable-debug"
        ];
        # The recorded command line and compiler name the external Xcode
        # installation; fixed descriptions replace them.
        postConfigure = ''
          sed -i \
            -e 's|^#define FFMPEG_CONFIGURATION .*|#define FFMPEG_CONFIGURATION "iPadOS arm64 static"|' \
            -e 's|^#define CC_IDENT .*|#define CC_IDENT "Apple clang"|' config.h
        '';
      };
      # iPadOS applications cannot load the modules as shared objects, so
      # mlt-static-modules.patch builds them as static libraries that the
      # framework links and registers by name.
      mlt = {
        patches = [
          ./patches/mlt-check-pointers-before-dereferencing.patch
          ./patches/mlt-remove-libavdevice.patch
          ./patches/mlt-static-modules.patch
        ];
        dependencies = [ sdl2 ];
        cmakeFlags = [ "-DRELOCATABLE=OFF" ];
      };
    };
  };
  inherit (shared)
    boost
    expat
    fontconfig
    freetype
    imath
    lcms2
    libjpeg-turbo
    openjpeg
    zlib
    ;

  qt = import ./qt.nix {
    inherit cross pkgs;
    dependencies = shared;
  };
  inherit (qt) qtbase;

  frameworks = import ../cross/kf6.nix {
    inherit
      cross
      libintl
      pkgs
      qtbase
      ;
    hostTooling = kf6HostTooling;
    platformFlags = [
      "-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY"
      "-DKF_SKIP_PO_PROCESSING=OFF"
    ];
    extra = {
      kconfig.patches = [ ../../packaging/ios/frameworks/patches/kconfig-ios-no-tools.patch ];
      kwidgetsaddons.patches = [
        ../../packaging/ios/frameworks/patches/kwidgetsaddons-ios-no-kcharselect-data.patch
      ];
      # The static libintl calls iconv from the SDK, as its intl.pc records.
      # KF6I18n exports the libraries given here as its link interface.
      ki18n.cmakeFlags = [ "-DLibIntl_LIBRARIES=${libintl}/lib/libintl.a;iconv" ];
    };
  };

  libintl = autotools "libintl" pkgs.gettext {
    nativeBuildInputs = [
      pkgs.gettext
      pkgs.perl
    ];
    preConfigure = "cd gettext-runtime";
    configureFlags = [
      "--disable-java"
      "--disable-csharp"
      "--disable-openmp"
      "--without-emacs"
      "--without-libiconv-prefix"
      "--without-libncurses-prefix"
      "am_cv_func_iconv_works=yes"
      "gl_cv_func_wcwidth_works=yes"
    ];
    makeFlags = [ "--directory=intl" ];
    postInstall = ''
      install -Dm644 ${./pkgconfig/intl.pc} "$out/lib/pkgconfig/intl.pc"
    '';
  };

  # LibrePaint's FindFFTW3 reads fftw3.pc and the headers. The CMake package of
  # an Autotools build defines no imported target, and the wisdom tools and
  # the manuals have no reader.
  fftw = autotools "fftw" pkgs.fftw {
    configureFlags = [
      "--disable-fortran"
      "--disable-doc"
    ];
    # FFTW records the compiler command line, which names the external Xcode
    # installation, in the library.
    postConfigure = ''
      sed -i 's|^#define FFTW_CC .*|#define FFTW_CC "clang (iPadOS arm64)"|' config.h
    '';
    installPhase = ''
      runHook preInstall
      make install-libLTLIBRARIES install-pkgconfigDATA
      make -C api install
      runHook postInstall
    '';
  };

  libde265 = cmake "libde265" pkgs.libde265 {
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DENABLE_DEC265=OFF"
      "-DENABLE_SDL=OFF"
    ];
  };

  x265 = cmake "x265" pkgs.x265 {
    sourceRoot = "x265_${pkgs.x265.version}/source";
    patches = pkgs.x265.patches or [ ];
    postPatch = ''
      substituteInPlace cmake/Version.cmake \
        --replace-fail "unknown" "${pkgs.x265.version}" \
        --replace-fail "0.0" "${pkgs.x265.version}"
    '';
    cmakeFlags = [
      "-DENABLE_SHARED=OFF"
      "-DENABLE_CLI=OFF"
      "-DENABLE_ASSEMBLY=OFF"
    ];
  };

  libaom = cmake "libaom" pkgs.libaom {
    nativeBuildInputs = [
      pkgs.perl
      pkgs.python3
      (pkgs.writeShellScriptBin "git" "echo v${pkgs.libaom.version}")
    ];
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DENABLE_APPS=OFF"
      "-DENABLE_TESTS=OFF"
      "-DENABLE_DOCS=OFF"
      "-DENABLE_EXAMPLES=OFF"
      "-DENABLE_TOOLS=OFF"
    ];
  };

  libheif = cmake "libheif" pkgs.libheif {
    # The static library links the built-in AOM backend through AOM::aom. The
    # patch installs a package configuration that loads the AOM package first.
    patches = [ ./patches/libheif-static-config-dependencies.patch ];
    dependencies = [
      libde265
      x265
      libaom
    ];
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DWITH_EXAMPLES=OFF"
      "-DWITH_GDK_PIXBUF=OFF"
      "-DWITH_LIBSHARPYUV=OFF"
      "-DBUILD_DOCUMENTATION=OFF"
      "-DENABLE_PLUGIN_LOADING=OFF"
      "-DWITH_LIBDE265=ON"
      "-DWITH_X265=ON"
      "-DWITH_AOM_DECODER=ON"
      "-DWITH_AOM_ENCODER=ON"
    ];
  };

  libraw = autotools "libraw" pkgs.libraw {
    dependencies = [ lcms2 ];
    nativeBuildInputs = [ pkgs.autoreconfHook ];
    configureFlags = [
      "--disable-examples"
      "--disable-jasper"
      "--disable-jpeg"
      "--disable-openmp"
    ];
    # Leaves out the copyright, license and changelog files.
    installTargets = [
      "install-libLTLIBRARIES"
      "install-nobase_includeHEADERS"
      "install-pkgconfigDATA"
    ];
  };

  yaml-cpp = cmake "yaml-cpp" pkgs.yaml-cpp {
    patches = pkgs.yaml-cpp.patches or [ ];
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DYAML_CPP_BUILD_TOOLS=OFF"
      "-DYAML_CPP_BUILD_CONTRIB=OFF"
    ];
  };

  pystring = meson "pystring" pkgs.pystring { };

  minizip-ng = cmake "minizip-ng" pkgs.minizip-ng {
    dependencies = [ zlib ];
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DMZ_COMPAT=OFF"
      "-DMZ_FETCH_LIBS=OFF"
      "-DMZ_BZIP2=OFF"
      "-DMZ_LZMA=OFF"
      "-DMZ_PPMD=OFF"
      "-DMZ_ZSTD=OFF"
      "-DMZ_OPENSSL=OFF"
      "-DMZ_LIBCOMP=OFF"
      "-DMZ_LIBBSD=OFF"
      "-DMZ_PKCRYPT=OFF"
      "-DMZ_WZAES=OFF"
    ];
  };

  opencolorio = cmake "opencolorio" pkgs.opencolorio {
    patches = (pkgs.opencolorio.patches or [ ]) ++ [
      ./patches/opencolorio-ios-system-monitor.patch
    ];
    dependencies = [
      expat
      imath
      yaml-cpp
      pystring
      minizip-ng
      zlib
    ];
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DOCIO_BUILD_APPS=OFF"
      "-DOCIO_BUILD_DOCS=OFF"
      "-DOCIO_BUILD_GPU_TESTS=OFF"
      "-DOCIO_BUILD_NUKE=OFF"
      "-DOCIO_BUILD_OPENFX=OFF"
      "-DOCIO_BUILD_PYTHON=OFF"
      "-DOCIO_BUILD_TESTS=OFF"
      "-DOCIO_INSTALL_EXT_PACKAGES=NONE"
      "-DOCIO_USE_SIMD=OFF"
      "-Dminizip-ng_INCLUDE_DIR=${minizip-ng}/include/minizip-ng"
    ];
  };

  poppler = cmake "poppler" pkgs.poppler {
    dependencies = [
      boost
      fontconfig
      freetype
      lcms2
      libintl
      libjpeg-turbo
      openjpeg
      qtbase
      zlib
    ];
    cmakeFlags = cross.platform.qtFlags qtbase ++ [
      ecmFlag
      "-DBUILD_SHARED_LIBS=OFF"
      "-DBUILD_GTK_TESTS=OFF"
      "-DBUILD_QT6_TESTS=OFF"
      "-DBUILD_CPP_TESTS=OFF"
      "-DBUILD_MANUAL_TESTS=OFF"
      "-DENABLE_BOOST=ON"
      "-DENABLE_BROTLI=OFF"
      "-DENABLE_CPP=OFF"
      "-DENABLE_GLIB=OFF"
      "-DENABLE_GOBJECT_INTROSPECTION=OFF"
      "-DENABLE_HARFBUZZ=OFF"
      "-DENABLE_LIBCURL=OFF"
      "-DENABLE_LIBOPENJPEG=openjpeg2"
      "-DENABLE_LCMS=ON"
      "-DENABLE_NSS3=OFF"
      "-DENABLE_GPGME=OFF"
      "-DENABLE_PGP_SIGNATURES=OFF"
      "-DENABLE_QT5=OFF"
      "-DENABLE_QT6=ON"
      "-DENABLE_LIBTIFF=OFF"
      "-DENABLE_UNSTABLE_API_ABI_HEADERS=ON"
      "-DENABLE_UTILS=OFF"
      "-DRUN_GPERF_IF_PRESENT=OFF"
      "-DFONT_CONFIGURATION=fontconfig"
      "-DLCMS2_INCLUDE_DIR=${lcms2}/include"
      "-DLCMS2_LIBRARIES=${lcms2}/lib/liblcms2.a"
    ];
  };

  libkdcraw = cmake "libkdcraw" pkgs.kdePackages.libkdcraw {
    patches = [
      ./patches/libkdcraw-static-libraw-config.patch
      ./patches/libkdcraw-heap-libraw-decoder.patch
    ];
    dependencies = [
      libraw
      qtbase
    ];
    cmakeFlags = cross.platform.qtFlags qtbase ++ [
      ecmFlag
      "-DBUILD_SHARED_LIBS=OFF"
    ];
  };

  # nixpkgs provides SDL2 through sdl2-compat, which loads SDL3 at run time and
  # has no static form. MLT uses the audio subsystem of the last SDL2 series.
  sdl2 =
    let
      version = "2.32.10";
    in
    cmake "sdl2"
      {
        inherit version;
        src = pkgs.fetchurl {
          url = "https://github.com/libsdl-org/SDL/releases/download/release-${version}/SDL2-${version}.tar.gz";
          sha256 = "0rairall0w18hffphpg2ndli2i5d4sdrx1x6cmf5717h632r6naz";
        };
        meta.license = lib.licenses.zlib;
      }
      {
        patches = [
          ./patches/sdl2-coreaudio-uikit.patch
          ./patches/sdl2-install-extras.patch
        ];
        # SDL_IsTablet calls SDL_IsIPad, which the disabled UIKit video driver
        # defines; without video the tablet query answers false.
        postPatch = ''
          substituteInPlace src/SDL.c \
            --replace-fail "#elif defined(__IPHONEOS__)" \
              "#elif defined(__IPHONEOS__) && defined(SDL_VIDEO_DRIVER_UIKIT)"
        '';
        cmakeFlags = [
          "-DSDL_SHARED=OFF"
          "-DSDL_STATIC=ON"
          "-DSDL_TEST=OFF"
          "-DSDL_VIDEO=OFF"
          "-DSDL_RENDER=OFF"
          "-DSDL_HAPTIC=OFF"
          "-DSDL_JOYSTICK=OFF"
          "-DSDL_HIDAPI=OFF"
          "-DSDL_SENSOR=OFF"
          "-DSDL_MISC=OFF"
          "-DSDL_POWER=OFF"
          "-DSDL_LOCALE=OFF"
          "-DSDL_FILESYSTEM=OFF"
          "-DSDL2_DISABLE_INSTALL_EXTRAS=ON"
        ];
      };
in
shared
// qt
// frameworks
// {
  inherit
    fftw
    libaom
    libde265
    libheif
    libintl
    libkdcraw
    libraw
    minizip-ng
    opencolorio
    poppler
    pystring
    sdl2
    x265
    yaml-cpp
    ;
}
