# The libraries that Android and iPadOS build from the same recipe. `extra`
# holds the arguments that one platform adds, see `recipe` in default.nix.
{
  cross,
  extra,
  libintl,
  pkgs,
  qt5compat,
  qtbase,
}:

let
  inherit (pkgs) lib;
  inherit (cross.platform) qtFlags sharedLibraries;

  cmake = cross.recipe extra cross.mkCMakePackage;
  autotools = cross.recipe extra cross.mkAutotoolsPackage;
  meson = cross.recipe extra cross.mkMesonPackage;
  codecPolicy = import ../ffmpeg/policy.nix { inherit lib; };
  ecmFlag = "-DECM_DIR=${pkgs.kdePackages.extra-cmake-modules}/share/ECM/cmake";
in
rec {
  boost = import ./boost.nix { inherit cross pkgs; };

  # The static-only CMake package of zlib lists the static component alone
  # and names ZLIB::ZLIB.
  zlib = cmake "zlib" pkgs.zlib {
    patches = [ ../ios/patches/zlib-static-cmake-config.patch ];
    cmakeFlags = [
      "-DZLIB_BUILD_TESTING=OFF"
      "-DZLIB_BUILD_SHARED=OFF"
    ];
  };

  libdeflate = cmake "libdeflate" pkgs.libdeflate {
    cmakeFlags = [
      "-DLIBDEFLATE_BUILD_SHARED_LIB=OFF"
      "-DLIBDEFLATE_BUILD_GZIP=OFF"
    ];
  };

  expat = cmake "expat" pkgs.expat {
    cmakeFlags = [
      "-DEXPAT_SHARED_LIBS=OFF"
      "-DEXPAT_BUILD_TOOLS=OFF"
      "-DEXPAT_BUILD_EXAMPLES=OFF"
      "-DEXPAT_BUILD_TESTS=OFF"
      "-DEXPAT_BUILD_DOCS=OFF"
    ];
  };

  libpng = cmake "libpng" pkgs.libpng {
    dependencies = [ zlib ];
    cmakeFlags = [
      "-DPNG_SHARED=OFF"
      "-DPNG_FRAMEWORK=OFF"
      "-DPNG_TESTS=OFF"
      "-DPNG_TOOLS=OFF"
    ];
  };

  # The build number would otherwise be the date of the build.
  libjpeg-turbo = cmake "libjpeg-turbo" pkgs.libjpeg_turbo {
    cmakeFlags = [
      "-DENABLE_SHARED=OFF"
      "-DWITH_TOOLS=OFF"
      "-DWITH_TESTS=OFF"
      "-DWITH_JPEG8=ON"
      "-DREQUIRE_SIMD=ON"
      "-DBUILD=19800101"
    ];
  };

  libwebp = cmake "libwebp" pkgs.libwebp {
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DWEBP_BUILD_CWEBP=OFF"
      "-DWEBP_BUILD_DWEBP=OFF"
      "-DWEBP_BUILD_GIF2WEBP=OFF"
      "-DWEBP_BUILD_IMG2WEBP=OFF"
      "-DWEBP_BUILD_VWEBP=OFF"
      "-DWEBP_BUILD_WEBPINFO=OFF"
      "-DWEBP_BUILD_WEBPMUX=OFF"
      "-DWEBP_BUILD_ANIM_UTILS=OFF"
      "-DWEBP_BUILD_EXTRAS=OFF"
    ];
  };

  # The package config of the static library defines the codec targets that
  # its library links. CMath_LIBRARY makes the export name libm instead of the
  # path in the SDK.
  libtiff = cmake "libtiff" pkgs.libtiff {
    patches = [ ../ios/patches/libtiff-static-config-dependencies.patch ];
    dependencies = [
      zlib
      libjpeg-turbo
      libdeflate
    ];
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=OFF"
      "-Dtiff-framework=OFF"
      "-Dtiff-tools=OFF"
      "-Dtiff-tests=OFF"
      "-Dtiff-contrib=OFF"
      "-Dtiff-docs=OFF"
      "-Dtiff-cxx=OFF"
      "-Dzlib=ON"
      "-Djpeg=ON"
      "-Dlibdeflate=ON"
      "-Dlerc=OFF"
      "-Dlzma=OFF"
      "-Dwebp=OFF"
      "-Dzstd=OFF"
      "-DCMath_LIBRARY:STRING=m"
    ];
  };

  openjpeg = cmake "openjpeg" pkgs.openjpeg {
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DBUILD_CODEC=OFF"
    ];
  };

  imath = cmake "imath" pkgs.imath { cmakeFlags = [ "-DBUILD_SHARED_LIBS=OFF" ]; };

  openexr = cmake "openexr" pkgs.openexr {
    dependencies = [
      imath
      libdeflate
    ];
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DOPENEXR_BUILD_TOOLS=OFF"
      "-DOPENEXR_BUILD_EXAMPLES=OFF"
    ];
  };

  json-c = cmake "json-c" pkgs.json_c {
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DBUILD_APPS=OFF"
      "-DDISABLE_EXTRA_LIBS=ON"
    ];
  };

  lcms2 = cmake "lcms2" pkgs.lcms2 {
    cmakeFlags = [
      "-DLCMS2_BUILD_SHARED=OFF"
      "-DLCMS2_BUILD_STATIC=ON"
      "-DLCMS2_BUILD_TOOLS=OFF"
      "-DLCMS2_BUILD_TESTS=OFF"
      "-DLCMS2_WITH_THREADS=ON"
      "-DLCMS2_WITH_FASTFLOAT=OFF"
      "-DLCMS2_WITH_THREADED_PLUGIN=OFF"
    ];
  };

  exiv2 = cmake "exiv2" pkgs.exiv2 {
    dependencies = [ zlib ];
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DEXIV2_BUILD_EXIV2_COMMAND=OFF"
      "-DEXIV2_BUILD_SAMPLES=OFF"
      "-DEXIV2_BUILD_UNIT_TESTS=OFF"
      "-DEXIV2_ENABLE_PNG=ON"
      "-DEXIV2_ENABLE_BMFF=ON"
      "-DEXIV2_ENABLE_LENSDATA=ON"
      "-DEXIV2_ENABLE_FILESYSTEM_ACCESS=ON"
      "-DEXIV2_ENABLE_XMP=OFF"
      "-DEXIV2_ENABLE_EXTERNAL_XMP=OFF"
      "-DEXIV2_ENABLE_INIH=OFF"
      "-DEXIV2_ENABLE_BROTLI=OFF"
      "-DEXIV2_ENABLE_VIDEO=OFF"
      "-DEXIV2_ENABLE_NLS=OFF"
      "-DBUILD_WITH_STACK_PROTECTOR=OFF"
    ];
  };

  freetype = cmake "freetype" pkgs.freetype {
    dependencies = [
      zlib
      libpng
    ];
    cmakeFlags = [
      "-DFT_REQUIRE_ZLIB=TRUE"
      "-DFT_REQUIRE_PNG=TRUE"
      "-DFT_DISABLE_BZIP2=TRUE"
      "-DFT_DISABLE_HARFBUZZ=TRUE"
      "-DFT_DISABLE_BROTLI=TRUE"
    ];
  };

  harfbuzz = cmake "harfbuzz" pkgs.harfbuzz {
    dependencies = [ freetype ];
    cmakeFlags = [
      "-DHB_HAVE_FREETYPE=ON"
      "-DHB_HAVE_GLIB=OFF"
      "-DHB_HAVE_ICU=OFF"
      "-DHB_HAVE_GRAPHITE2=OFF"
      "-DHB_BUILD_UTILS=OFF"
      "-DHB_BUILD_SUBSET=OFF"
      "-DHB_BUILD_RASTER=OFF"
      "-DHB_BUILD_VECTOR=OFF"
      "-DBUILD_FRAMEWORK=OFF"
    ];
  };

  brotli = cmake "brotli" pkgs.brotli {
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DBROTLI_BUILD_TOOLS=OFF"
    ];
  };

  libhwy = cmake "libhwy" pkgs.libhwy {
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DHWY_ENABLE_TESTS=OFF"
      "-DHWY_ENABLE_EXAMPLES=OFF"
    ];
  };

  # libjxl's FindHWY module promotes its imported target globally. Highway's
  # package config creates a directory-scoped target that is not visible to
  # libjxl's sibling directories.
  libjxl = cmake "libjxl" pkgs.libjxl {
    dependencies = [
      brotli
      libhwy
      lcms2
    ];
    cmakeFlags = [
      "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=FALSE"
      "-DBUILD_SHARED_LIBS=OFF"
      "-DJPEGXL_STATIC=ON"
      "-DJPEGXL_ENABLE_TOOLS=OFF"
      "-DJPEGXL_ENABLE_DEVTOOLS=OFF"
      "-DJPEGXL_ENABLE_FUZZERS=OFF"
      "-DJPEGXL_ENABLE_BENCHMARK=OFF"
      "-DJPEGXL_ENABLE_DOXYGEN=OFF"
      "-DJPEGXL_ENABLE_EXAMPLES=OFF"
      "-DJPEGXL_ENABLE_MANPAGES=OFF"
      "-DJPEGXL_ENABLE_PLUGINS=OFF"
      "-DJPEGXL_ENABLE_JNI=OFF"
      "-DJPEGXL_ENABLE_OPENEXR=OFF"
      "-DJPEGXL_ENABLE_SJPEG=OFF"
      "-DJPEGXL_ENABLE_SKCMS=OFF"
      "-DJPEGXL_FORCE_SYSTEM_BROTLI=ON"
      "-DJPEGXL_FORCE_SYSTEM_HWY=ON"
      "-DJPEGXL_FORCE_SYSTEM_LCMS2=ON"
    ];
  };

  immer = cmake "immer" pkgs.immer {
    cmakeFlags = [
      "-Dimmer_BUILD_TESTS=OFF"
      "-Dimmer_BUILD_EXAMPLES=OFF"
      "-Dimmer_BUILD_DOCS=OFF"
      "-Dimmer_BUILD_EXTRAS=OFF"
    ];
  };

  zug = cmake "zug" pkgs.zug {
    cmakeFlags = [
      "-Dzug_BUILD_TESTS=OFF"
      "-Dzug_BUILD_EXAMPLES=OFF"
      "-Dzug_BUILD_DOCS=OFF"
    ];
  };

  lager = cmake "lager" pkgs.lager {
    dependencies = [
      boost
      zug
    ];
    cmakeFlags = [
      "-Dlager_BUILD_TESTS=OFF"
      "-Dlager_BUILD_FAILURE_TESTS=OFF"
      "-Dlager_BUILD_EXAMPLES=OFF"
      "-Dlager_BUILD_DEBUGGER_EXAMPLES=OFF"
      "-Dlager_BUILD_DOCS=OFF"
      "-Dlager_EMBED_RESOURCES_PATH=OFF"
    ];
  };

  eigen = cmake "eigen" pkgs.eigen {
    cmakeFlags = [
      "-DEIGEN_BUILD_BLAS=OFF"
      "-DEIGEN_BUILD_LAPACK=OFF"
      "-DEIGEN_BUILD_DOC=OFF"
      "-DEIGEN_BUILD_DEMOS=OFF"
    ];
  };

  xsimd = cmake "xsimd" pkgs.xsimd { };

  # The install targets leave out the manuals, which have no configure option.
  # --disable-builddir keeps the build in the source tree.
  libffi = autotools "libffi" pkgs.libffiReal {
    configureFlags = [
      "--with-gcc-arch=generic"
      "--disable-builddir"
      "--disable-docs"
    ];
    installPhase = ''
      runHook preInstall
      make install-toolexeclibLTLIBRARIES install-pkgconfigDATA
      make -C include install
      runHook postInstall
    '';
  };

  # PCRE2 has no configure option for its programs, its POSIX wrapper library
  # or its manuals. GLib reads the library, pcre2.h and libpcre2-8.pc.
  pcre2 = autotools "pcre2" pkgs.pcre2 {
    configureFlags = [
      "--disable-pcre2-16"
      "--disable-pcre2-32"
      "--disable-jit"
    ];
    buildFlags = [ "libpcre2-8.la" ];
    installTargets = [
      "install-libLTLIBRARIES"
      "install-nodist_includeHEADERS"
      "install-pkgconfigDATA"
      "lib_LTLIBRARIES=libpcre2-8.la"
      "pkgconfig_DATA=libpcre2-8.pc"
    ];
  };

  gsl = autotools "gsl" pkgs.gsl {
    # The patch keeps the programs, gsl-config, the Autoconf macro and the
    # manuals out of the install.
    patches = [ ../ios/patches/gsl-library-only-install.patch ];
    nativeBuildInputs = [ pkgs.autoreconfHook ];
  };

  giflib = autotools "giflib" pkgs.giflib {
    makeFlags = [ "PREFIX=${builtins.placeholder "out"}" ];
    buildFlags = [ "libgif.a" ];
    installTargets = [
      "install-include"
      "install-static-lib"
    ];
  };

  libunibreak = autotools "libunibreak" pkgs.libunibreak {
    nativeBuildInputs = [ pkgs.autoreconfHook ];
  };

  # The cached results replace probes that run target programs.
  fontconfig = autotools "fontconfig" pkgs.fontconfig {
    dependencies = [
      expat
      freetype
    ];
    nativeBuildInputs = [
      pkgs.gperf
      pkgs.python3
    ];
    configureFlags = [
      "--disable-docs"
      "--disable-docbook"
      "--disable-nls"
      "--disable-cache-build"
      "--disable-iconv"
      "--disable-libxml2"
      "ac_cv_func_snprintf=yes"
      "ac_cv_func_vsnprintf=yes"
      "ac_cv_va_copy=C99"
      "fc_cv_c99_vsnprintf=yes"
    ];
    # The programs, the configuration files and the manuals stay out.
    buildPhase = ''
      runHook preBuild
      for directory in fc-const fc-genericfamily src; do
        make -j"$NIX_BUILD_CORES" -C "$directory" all
      done
      runHook postBuild
    '';
    installPhase = ''
      runHook preInstall
      make -C src install
      make -C fontconfig install
      make install-pkgconfigDATA
      runHook postInstall
    '';
  };

  fribidi = meson "fribidi" pkgs.fribidi {
    mesonFlags = [
      "-Ddocs=false"
      "-Dbin=false"
      "-Dtests=false"
    ];
  };

  glib = meson "glib" pkgs.glib {
    dependencies = [
      zlib
      libffi
      pcre2
    ];
    mesonFlags = [
      "-Ddocumentation=false"
      "-Dintrospection=disabled"
      "-Dnls=disabled"
      "-Dtests=false"
      "-Dlibelf=disabled"
      "-Ddtrace=false"
      "-Dsystemtap=false"
      "-Dsysprof=disabled"
      "-Dxattr=false"
      "-Dman=false"
    ];
    # The devel tag leaves out the programs and their shell completions.
    mesonInstallTags = [ "devel" ];
  };

  libmypaint = autotools "libmypaint" pkgs.libmypaint {
    # IT_PROG_INTLTOOL must not be conditional in current Autoconf.
    patches = [ ../ios/patches/libmypaint-regular-gettext.patch ];
    dependencies = [
      glib
      json-c
    ];
    nativeBuildInputs = [
      pkgs.autoreconfHook
      pkgs.gettext
      pkgs.intltool
      pkgs.python3
    ];
    postPatch = ''
      python3 generate.py mypaint-brush-settings-gen.h brushsettings-gen.h
    '';
    configureFlags = [ "--disable-i18n" ];
  };

  quazip = cmake "quazip" pkgs.qt6Packages.quazip {
    dependencies = [
      qtbase
      qt5compat
      zlib
    ];
    cmakeFlags = qtFlags qtbase ++ [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DQT_ADDITIONAL_PACKAGES_PREFIX_PATH=${qt5compat}"
      "-DQUAZIP_QT_MAJOR_VERSION=6"
      "-DQUAZIP_BZIP2=OFF"
      "-DQUAZIP_ENABLE_TESTS=OFF"
      "-DQUAZIP_FETCH_LIBS=OFF"
      "-DQUAZIP_USE_QT_ZLIB=OFF"
    ];
  };

  kseexpr = cmake "kseexpr" pkgs.kseexpr {
    # KSeExpr converts negative coordinates to unsigned integers, which arm64
    # clamps to zero where x86_64 wraps them, so cellnoise, voronoi, hash and
    # pick render differently.  The fix lies inside the library's built-in
    # functions, so no application-side change can provide it.  Remove the
    # patch when a KSeExpr release includes it.
    patches = (pkgs.kseexpr.patches or [ ]) ++ [ ../patches/kseexpr-negative-integer-conversion.patch ];
    dependencies = [ qtbase ];
    nativeBuildInputs = [
      pkgs.bison
      pkgs.flex
      pkgs.gettext
    ];
    cmakeFlags = qtFlags qtbase ++ [
      "-DBUILD_SHARED_LIBS=${sharedLibraries}"
      "-DENABLE_LLVM_BACKEND=OFF"
      "-DENABLE_QT6=ON"
      "-DBUILD_TESTS=OFF"
      "-DBUILD_DEMOS=OFF"
      "-DBUILD_DOC=OFF"
      "-DBUILD_UTILS=OFF"
      # The catalogs of the expression editor, which upstream Krita ships.
      # ECMPoQmTools converts them with the Linguist tools of the build
      # machine.
      "-DBUILD_TRANSLATIONS=ON"
      "-DQt6LinguistTools_DIR=${pkgs.qt6.qttools}/lib/cmake/Qt6LinguistTools"
      "-DUSE_PREGENERATED_FILES=OFF"
      "-DECM_DIR=${pkgs.kdePackages.extra-cmake-modules}/share/ECM/cmake"
    ];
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
    # The HEIF export encodes 16-bit and floating-point images as 12-bit HEVC,
    # which an 8-bit x265 rejects. As in Krita and nixpkgs, the 10-bit and
    # 12-bit encoders are built first and linked into the 8-bit library.
    preConfigure = ''
      for depth in 10 12; do
        main12=OFF
        [ "$depth" = 12 ] && main12=ON
        cmake -S . -B "_build$depth" $cmakeFlags -DHIGH_BIT_DEPTH=ON \
          -DMAIN12="$main12" -DEXPORT_C_API=OFF
        cmake --build "_build$depth" --parallel "$NIX_BUILD_CORES"
      done
      cmakeFlags="$cmakeFlags -DEXTRA_LIB=$PWD/_build10/libx265.a;$PWD/_build12/libx265.a"
    '';
    cmakeFlags = [
      "-DENABLE_SHARED=OFF"
      "-DENABLE_CLI=OFF"
      "-DENABLE_ASSEMBLY=OFF"
      "-DLINKED_10BIT=ON"
      "-DLINKED_12BIT=ON"
    ];
    # The static library of x265 holds only the 8-bit objects, and consumers
    # link libx265 alone, so the 10-bit and 12-bit objects join that archive.
    postInstall = ''
      ar=$(sed -n 's/^CMAKE_AR:FILEPATH=//p' CMakeCache.txt)
      ranlib=$(sed -n 's/^CMAKE_RANLIB:FILEPATH=//p' CMakeCache.txt)
      mkdir _merge
      (cd _merge && "$ar" x "$out/lib/libx265.a")
      for depth in 10 12; do
        mkdir "_merge$depth"
        (cd "_merge$depth" && "$ar" x "../../_build$depth/libx265.a")
        for object in "_merge$depth"/*; do
          mv "$object" "_merge/x265_''${depth}bit_''${object##*/}"
        done
      done
      # Apple ar extracts the symbol index as a member, and an archive that
      # holds it again keeps none of the members after it.
      rm -f _merge/__.SYMDEF* _merge/x265_*bit___.SYMDEF*
      rm "$out/lib/libx265.a"
      "$ar" qc "$out/lib/libx265.a" _merge/*
      "$ranlib" "$out/lib/libx265.a"
    '';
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

  # Android links one shared libheif into the HEIF import and the HEIF
  # export, which would otherwise each carry the codecs.
  libheif = cmake "libheif" pkgs.libheif {
    # The static library links the built-in AOM backend through AOM::aom. The
    # patch installs a package configuration that loads the AOM package first.
    patches = [ ../ios/patches/libheif-static-config-dependencies.patch ];
    dependencies = [
      libde265
      x265
      libaom
    ];
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=${sharedLibraries}"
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
      ../ios/patches/opencolorio-ios-system-monitor.patch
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
    cmakeFlags = qtFlags qtbase ++ [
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
      ../ios/patches/libkdcraw-static-libraw-config.patch
      ../ios/patches/libkdcraw-heap-libraw-decoder.patch
    ];
    dependencies = [
      libraw
      qtbase
    ];
    cmakeFlags = qtFlags qtbase ++ [
      ecmFlag
      "-DBUILD_SHARED_LIBS=OFF"
    ];
  };

  # MLT 7.38 reads AVCodec.sample_fmts and pix_fmts, which FFmpeg 9 removed.
  # Move to a newer FFmpeg together with MLT. The in-process encoder writes
  # GIF, WebP and APNG, MLT reads audio, and the video import decodes the
  # VP8, VP9, AV1, MPEG-4 Part 2 and Motion JPEG video of WebM, Matroska and
  # AVI files; the system frameworks encode video and decode H.264.
  ffmpeg = autotools "ffmpeg" pkgs.ffmpeg_8 {
    dependencies = [
      libaom
      libwebp
      zlib
    ];
    # FFmpeg's configure is its own script and rejects the Autoconf options.
    configurePhase = ''
      runHook preConfigure
      ./configure \
        --prefix="$out" \
        --enable-cross-compile \
        --cc="$CC" \
        --cxx="$CXX" \
        --ar="$AR" \
        --nm="$NM" \
        --ranlib="$RANLIB" \
        --strip="$STRIP" \
        --host-cc="''${CC_FOR_BUILD:-cc}" \
        --extra-cflags="$CFLAGS $CPPFLAGS" \
        --extra-ldflags="$LDFLAGS" \
        --pkg-config="$PKG_CONFIG" \
        --pkg-config-flags=--static \
        --enable-pic \
        --disable-autodetect \
        --disable-doc \
        --disable-programs \
        --disable-avdevice \
        --enable-zlib \
        --enable-libaom \
        --enable-libwebp \
        ${lib.escapeShellArgs (codecPolicy.configureFlags "mobile")} \
        $platformFlags
      ${codecPolicy.checkConfiguredCodecs "mobile"}
      runHook postConfigure
    '';
    # The default target also installs the API examples.
    installTargets = [
      "install-libs"
      "install-headers"
    ];
  };

  mlt =
    let
      version = "7.38.0";
    in
    cmake "mlt"
      {
        inherit version;
        src = pkgs.fetchurl {
          url = "https://github.com/mltframework/mlt/releases/download/v${version}/mlt-${version}.tar.gz";
          sha256 = "b8f0a23c89e9250edc5038d745537c382367bf2ad3dad5d5c7cd13b0fe1c4144";
        };
        meta.license = lib.licenses.gpl3Plus;
      }
      {
        dependencies = [ ffmpeg ];
        cmakeFlags = [
          "-DBUILD_SHARED_LIBS=ON"
          "-DMOD_AVFORMAT=ON"
          "-DMOD_DECKLINK=OFF"
          "-DMOD_FREI0R=OFF"
          "-DMOD_GDK=OFF"
          "-DMOD_JACKRACK=OFF"
          "-DMOD_KDENLIVE=OFF"
          "-DMOD_MOVIT=OFF"
          "-DMOD_NORMALIZE=OFF"
          "-DMOD_OLDFILM=OFF"
          "-DMOD_OPENCV=OFF"
          "-DMOD_OPENFX=OFF"
          "-DMOD_PLUS=ON"
          "-DMOD_PLUSGPL=OFF"
          "-DMOD_QT=OFF"
          "-DMOD_QT6=OFF"
          "-DMOD_RESAMPLE=OFF"
          "-DMOD_RTAUDIO=OFF"
          "-DMOD_RUBBERBAND=OFF"
          "-DMOD_SDL2=ON"
          "-DMOD_SOX=OFF"
          "-DMOD_SPATIALAUDIO=OFF"
          "-DMOD_VIDSTAB=OFF"
          "-DMOD_VORBIS=OFF"
          "-DMOD_XINE=OFF"
          "-DMOD_XML=OFF"
          "-DUSE_LV2=OFF"
          "-DUSE_VST2=OFF"
        ];
      };
}
