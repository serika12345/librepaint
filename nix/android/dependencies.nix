{
  android,
  manifestFile,
  pkgs,
  qt5compat,
  qtbase,
}:

let
  inherit (pkgs) lib;
  manifest = lib.importJSON manifestFile;
  packageByName = builtins.listToAttrs (
    map (package: {
      name = package.name;
      value = package;
    }) manifest.packages
  );
  spec = name: packageByName.${name};

  mkCMakePackage = import ./mk-cmake-package.nix { inherit android pkgs; };
  mkAutotoolsPackage = import ./mk-autotools-package.nix { inherit android pkgs; };
  mkMesonPackage = import ./mk-meson-package.nix { inherit android pkgs; };

  cmakePackage =
    name: sourcePackage: dependencies: extra:
    let
      packageSpec = spec name;
    in
    mkCMakePackage (
      {
        pname = "${name}-android-${android.abi}";
        inherit dependencies;
        inherit (sourcePackage) version;
        src = sourcePackage.src;
        cmakeFlags = packageSpec.cmake_args or [ ];
        requiredPaths = (packageSpec.required_paths or [ ]) ++ (packageSpec.artifacts or [ ]);
        meta = { inherit (sourcePackage.meta) license; };
      }
      // extra
    );

  autotoolsPackage =
    name: sourcePackage: dependencies: extra:
    let
      packageSpec = spec name;
    in
    mkAutotoolsPackage (
      {
        pname = "${name}-android-${android.abi}";
        inherit dependencies;
        inherit (sourcePackage) version;
        src = sourcePackage.src;
        configureFlags = packageSpec.configure_args or [ ];
        requiredPaths = (packageSpec.required_paths or [ ]) ++ (packageSpec.artifacts or [ ]);
        meta = { inherit (sourcePackage.meta) license; };
      }
      // extra
    );

  # The static-only CMake package of zlib lists the static component alone
  # and names ZLIB::ZLIB, as on iPadOS.
  zlib = cmakePackage "zlib" pkgs.zlib [ ] {
    patches = [ ../ios/patches/zlib-static-cmake-config.patch ];
  };
  # The .clip import links SQLite. Its symbols stay hidden in the plugin,
  # apart from the copy inside the SQL driver of Qt.
  sqlite = mkCMakePackage {
    pname = "sqlite-android-${android.abi}";
    inherit (pkgs.sqlite) version;
    src = import ../sqlite-amalgamation.nix { inherit pkgs; };
    preConfigureCommands = ''
      cat > CMakeLists.txt <<'EOF'
      cmake_minimum_required(VERSION 3.22)
      project(sqlite C)
      add_library(sqlite3 STATIC sqlite3.c)
      target_compile_definitions(sqlite3 PRIVATE SQLITE_OMIT_LOAD_EXTENSION SQLITE_THREADSAFE=1)
      set_target_properties(sqlite3 PROPERTIES C_VISIBILITY_PRESET hidden)
      install(TARGETS sqlite3 ARCHIVE DESTINATION lib)
      install(FILES sqlite3.h DESTINATION include)
      EOF
    '';
    requiredPaths = [
      "include/sqlite3.h"
      "lib/libsqlite3.a"
    ];
    meta = { inherit (pkgs.sqlite.meta) license; };
  };
  libdeflate = cmakePackage "libdeflate" pkgs.libdeflate [ ] { };
  expat = cmakePackage "expat" pkgs.expat [ ] { };
  libpng = cmakePackage "libpng" pkgs.libpng [ zlib ] { };
  libjpeg-turbo = cmakePackage "libjpeg-turbo" pkgs.libjpeg_turbo [ ] { };
  # The NDK compiler links libm without -lm, so the probe of libwebp would
  # remove -lm from the pkg-config files that static consumers link with.
  libwebp = cmakePackage "libwebp" pkgs.libwebp [ ] {
    cmakeFlags = (spec "libwebp").cmake_args ++ [ "-DHAVE_MATH_LIBRARY=OFF" ];
  };
  libtiff =
    cmakePackage "libtiff" pkgs.libtiff
      [
        zlib
        libjpeg-turbo
        libdeflate
      ]
      {
        # The package config of the static library defines the codec targets
        # that its library links.
        patches = [ ../ios/patches/libtiff-static-config-dependencies.patch ];
      };
  openjpeg = cmakePackage "openjpeg" pkgs.openjpeg [ ] { };
  imath = cmakePackage "imath" pkgs.imath [ ] { };
  openexr =
    cmakePackage "openexr" pkgs.openexr
      [
        imath
        libdeflate
      ]
      {
        cmakeFlags = (spec "openexr").cmake_args ++ [ "-DBUILD_TESTING=OFF" ];
      };
  json-c = cmakePackage "json-c" pkgs.json_c [ ] { };
  lcms2 = cmakePackage "lcms2" pkgs.lcms2 [ ] { };
  exiv2 = cmakePackage "exiv2" pkgs.exiv2 [ zlib ] { };
  freetype = cmakePackage "freetype" pkgs.freetype [
    zlib
    libpng
  ] { };
  harfbuzz = cmakePackage "harfbuzz" pkgs.harfbuzz [ freetype ] {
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
  brotli = cmakePackage "brotli" pkgs.brotli [ ] { };
  libhwy = cmakePackage "libhwy" pkgs.libhwy [ ] { };
  libjxl =
    cmakePackage "libjxl" pkgs.libjxl
      [
        brotli
        libhwy
        lcms2
      ]
      {
        # libjxl's FindHWY module promotes its imported target globally. Highway's
        # package config creates a directory-scoped target that is not visible to
        # libjxl's sibling directories.
        cmakeFlags = (spec "libjxl").cmake_args ++ [ "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=FALSE" ];
      };

  fftw = mkCMakePackage {
    pname = "fftw-android-${android.abi}";
    inherit (pkgs.fftw) version src;
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DBUILD_TESTS=OFF"
      "-DENABLE_THREADS=ON"
    ]
    ++ lib.optionals (android.abi == "x86_64") [
      "-DENABLE_SSE=ON"
      "-DENABLE_SSE2=ON"
    ];
    requiredPaths = [
      "include/fftw3.h"
      "lib/libfftw3.a"
    ];
    meta = { inherit (pkgs.fftw.meta) license; };
  };
  gsl = mkAutotoolsPackage {
    pname = "gsl-android-${android.abi}";
    inherit (pkgs.gsl) version src;
    configureFlags = [ "--disable-dependency-tracking" ];
    # The patch of the iPadOS package keeps the programs, gsl-config, the
    # Autoconf macro and the manuals out of the install.
    patches = [ ../ios/patches/gsl-library-only-install.patch ];
    autoreconf = true;
    requiredPaths = [
      "include/gsl/gsl_math.h"
      "lib/libgsl.a"
      "lib/libgslcblas.a"
    ];
    meta = { inherit (pkgs.gsl.meta) license; };
  };

  immer = cmakePackage "immer" pkgs.immer [ ] { };
  zug = cmakePackage "zug" pkgs.zug [ ] { };

  boost = pkgs.stdenvNoCC.mkDerivation {
    pname = "boost-android-${android.abi}";
    inherit (pkgs.boost) version;
    src = pkgs.boost.src;
    # Android x86_64 long double is IEEE binary128, but Boost.Math's x86
    # fp_traits branch assumes the 80-bit format. Remove when upstream selects
    # by LDBL_MANT_DIG before the architecture.
    patches = lib.optional (
      android.abi == "x86_64"
    ) ./patches/boost-math-x86_64-binary128-long-double.patch;
    dontConfigure = true;
    dontBuild = true;
    installPhase = ''
      runHook preInstall
      mkdir -p "$out/include" "$out/lib/cmake/Boost-${pkgs.boost.version}"
      cp -a boost "$out/include/boost"
      cat > "$out/lib/cmake/Boost-${pkgs.boost.version}/BoostConfig.cmake" <<'EOF'
      get_filename_component(_BOOST_PREFIX "''${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
      set(Boost_FOUND TRUE)
      set(Boost_VERSION "${pkgs.boost.version}")
      set(Boost_VERSION_STRING "${pkgs.boost.version}")
      if(NOT TARGET Boost::headers)
        add_library(Boost::headers INTERFACE IMPORTED)
        set_target_properties(Boost::headers PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "''${_BOOST_PREFIX}/include")
      endif()
      if(NOT TARGET Boost::boost)
        add_library(Boost::boost INTERFACE IMPORTED)
        set_target_properties(Boost::boost PROPERTIES INTERFACE_LINK_LIBRARIES Boost::headers)
      endif()
      if(NOT TARGET Boost::disable_autolinking)
        add_library(Boost::disable_autolinking INTERFACE IMPORTED)
        set_target_properties(Boost::disable_autolinking PROPERTIES INTERFACE_COMPILE_DEFINITIONS BOOST_ALL_NO_LIB)
      endif()
      EOF
      test -f "$out/include/boost/version.hpp"
      runHook postInstall
    '';
    meta = { inherit (pkgs.boost.meta) license; };
  };

  lager = cmakePackage "lager" pkgs.lager [
    boost
    zug
  ] { };
  eigen = cmakePackage "eigen" pkgs.eigen [ ] { };
  xsimd = cmakePackage "xsimd" pkgs.xsimd [ ] { };

  # The manifest shared with iPadOS names the build and install targets that
  # select the libraries, headers and pkg-config files.
  libffi = autotoolsPackage "libffi" pkgs.libffiReal [ ] {
    installTargets = (spec "libffi").make_install_targets;
  };
  pcre2 = autotoolsPackage "pcre2" pkgs.pcre2 [ ] {
    buildTargets = (spec "pcre2").make_targets;
    installTargets = (spec "pcre2").make_install_targets;
  };
  fribidiSpec = spec "fribidi";
  fribidi = mkMesonPackage {
    pname = "fribidi-android-${android.abi}";
    inherit (pkgs.fribidi) version;
    src = pkgs.fribidi.src;
    mesonFlags = fribidiSpec.meson_args;
    requiredPaths = fribidiSpec.required_paths ++ fribidiSpec.artifacts;
    meta = { inherit (pkgs.fribidi.meta) license; };
  };
  glibSpec = spec "glib";
  proxyLibintlSource = pkgs.fetchurl {
    url = "https://github.com/frida/proxy-libintl/archive/refs/tags/0.5.tar.gz";
    hash = "sha256-96HL11ebqvV1xm+dmftilemwaEoosJWWfP2heFdZUwM=";
  };
  glib = mkMesonPackage {
    pname = "glib-android-${android.abi}";
    inherit (pkgs.glib) version;
    src = pkgs.glib.src;
    dependencies = [
      zlib
      libffi
      pcre2
    ];
    mesonFlags = glibSpec.meson_args ++ [
      "-Dlibmount=disabled"
      "-Dselinux=disabled"
    ];
    nativeBuildInputs = [ pkgs.gettext ];
    # GLib requires dcgettext(), which Android's libintl-lite does not expose.
    # Materialize GLib's pinned proxy-libintl fallback from a fixed source
    # archive so Meson never downloads it during the sandboxed build.
    preConfigureCommands = ''
      mkdir -p subprojects/proxy-libintl-0.5
      tar --extract \
        --file ${proxyLibintlSource} \
        --strip-components=1 \
        --directory subprojects/proxy-libintl-0.5
      # The application links libintl-lite as libintl.a with its libintl.h.
      patch -p1 -d subprojects/proxy-libintl-0.5 \
        < ${./patches/proxy-libintl-glib-library-name.patch}
    '';
    # The devel tag leaves out the programs and their shell completions.
    installTags = [ "devel" ];
    requiredPaths = glibSpec.required_paths ++ glibSpec.artifacts;
    meta = { inherit (pkgs.glib.meta) license; };
  };
  libmypaint =
    autotoolsPackage "libmypaint" pkgs.libmypaint
      [
        glib
        json-c
      ]
      {
        autoreconf = true;
        nativeBuildInputs = [
          pkgs.gettext
          pkgs.glib.dev
          pkgs.intltool
          pkgs.python3
        ];
        preConfigure = ''
          substituteInPlace configure.ac \
            --replace-fail '  IT_PROG_INTLTOOL' 'IT_PROG_INTLTOOL'
          python3 generate.py mypaint-brush-settings-gen.h brushsettings-gen.h
        '';
      };

  libunibreak = autotoolsPackage "libunibreak" pkgs.libunibreak [ ] {
    autoreconf = true;
  };
  fontconfig =
    autotoolsPackage "fontconfig" pkgs.fontconfig
      [
        expat
        freetype
        libpng
        zlib
      ]
      {
        buildTargets = (spec "fontconfig").make_targets;
        configureCache = (spec "fontconfig").configure_cache;
        configureFlags = [
          "--disable-docs"
          "--disable-docbook"
          "--disable-nls"
          "--disable-cache-build"
          "--disable-iconv"
          "--disable-libxml2"
          "--with-default-fonts=/system/fonts"
          "--with-add-fonts=/system/fonts"
        ];
        installTargets = (spec "fontconfig").make_install_targets;
        nativeBuildInputs = [
          pkgs.gperf
          pkgs.python3
        ];
      };

  libintlSpec = spec "libintl";
  libintlLiteRevision = "ba1514607d02ce3711d828e784a7e9e2bb25aa84";
  libintl = mkCMakePackage {
    pname = "libintl-lite-android-${android.abi}";
    version = builtins.substring 0 12 libintlLiteRevision;
    src = pkgs.fetchurl {
      url = "https://github.com/j-jorge/libintl-lite/archive/${libintlLiteRevision}.tar.gz";
      hash = "sha256-bP6TtjJMp1XattlfcMYXw6VqVVYN6C0EHF3A2rIjDO0=";
    };
    # The shared manifest describes the gettext runtime of iPadOS; libintl-lite
    # installs its header, its library and a CMake package.
    requiredPaths = [
      "include/libintl.h"
      "lib/cmake/LibIntlConfig.cmake"
    ]
    ++ libintlSpec.artifacts;
    meta.license = lib.licenses.boost;
  };

  giflib = pkgs.stdenv.mkDerivation {
    pname = "giflib-android-${android.abi}";
    inherit (pkgs.giflib) version;
    src = pkgs.giflib.src;
    strictDeps = true;
    dontPatchELF = true;
    dontStrip = true;
    buildPhase = ''
      runHook preBuild
      make -j"$NIX_BUILD_CORES" libgif.a \
        CC=${android.clang} \
        AR=${android.toolBin}/llvm-ar \
        RANLIB=${android.toolBin}/llvm-ranlib
      runHook postBuild
    '';
    installPhase = ''
      runHook preInstall
      make install-include install-static-lib PREFIX="$out"
      runHook postInstall
    '';
    meta = { inherit (pkgs.giflib.meta) license; };
  };

  quazipSpec = spec "quazip";
  quazip = mkCMakePackage {
    pname = "quazip-android-${android.abi}";
    inherit (pkgs.qt6Packages.quazip) version;
    src = pkgs.qt6Packages.quazip.src;
    cmakeToolchainFile = "${qtbase}/lib/cmake/Qt6/qt.toolchain.cmake";
    dependencies = [
      qtbase
      qt5compat
      zlib
    ];
    cmakeFlags = quazipSpec.cmake_args ++ [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DQT_ADDITIONAL_PACKAGES_PREFIX_PATH=${qt5compat}"
      "-DQT_HOST_PATH=${qtbase.hostQt}"
      "-DQUAZIP_INSTALL=ON"
      "-DQUAZIP_USE_QT_ZLIB=OFF"
      "-DZLIB_ROOT=${zlib}"
    ];
    requiredPaths = quazipSpec.required_paths ++ quazipSpec.artifacts;
    meta = { inherit (pkgs.qt6Packages.quazip.meta) license; };
  };
in
{
  inherit
    boost
    brotli
    eigen
    exiv2
    expat
    fontconfig
    fftw
    freetype
    fribidi
    giflib
    glib
    gsl
    harfbuzz
    imath
    immer
    json-c
    lager
    lcms2
    libdeflate
    libffi
    libhwy
    libintl
    libjpeg-turbo
    libjxl
    libmypaint
    libpng
    libtiff
    libunibreak
    libwebp
    openexr
    openjpeg
    pcre2
    quazip
    sqlite
    xsimd
    zlib
    zug
    ;
}
