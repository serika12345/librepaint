# The libraries of the Android application below KDE Frameworks and beside
# them: the additions to the shared recipes of nix/cross and the libraries
# that only Android builds.
{
  android,
  cross,
  dependencyRecipes,
  kf6,
  pkgs,
  qt5compat,
  qtbase,
}:

let
  inherit (pkgs) lib;
  cmake = cross.recipe { } cross.mkCMakePackage;

  shared = import ../cross/dependencies.nix {
    inherit
      cross
      libintl
      pkgs
      qt5compat
      qtbase
      ;
    extra = {
      # The NDK compiler links libm without -lm, so the probe of libwebp would
      # remove -lm from the pkg-config files that static consumers link with.
      libwebp.cmakeFlags = [ "-DHAVE_MATH_LIBRARY=OFF" ];
      fontconfig = {
        configureFlags = [
          "--with-default-fonts=/system/fonts"
          "--with-add-fonts=/system/fonts"
        ];
        # krita/main.cc points Fontconfig at the fonts.conf and conf.d that
        # the APK extracts, as upstream Krita's Android package carries them;
        # without them the text tool lists no system font.
        postInstall = ''
          make install-data-local
          make -C conf.d install
        '';
      };
      # GLib requires dcgettext(), which Android's libintl-lite does not
      # expose. Materialize GLib's pinned proxy-libintl fallback from a fixed
      # source archive so Meson never downloads it during the sandboxed build.
      glib = {
        mesonFlags = [
          "-Dlibmount=disabled"
          "-Dselinux=disabled"
        ];
        nativeBuildInputs = [ pkgs.gettext ];
        preConfigure = ''
          mkdir -p subprojects/proxy-libintl-0.5
          tar --extract \
            --file ${proxyLibintlSource} \
            --strip-components=1 \
            --directory subprojects/proxy-libintl-0.5
          # The application links libintl-lite as libintl.a with its libintl.h.
          patch -p1 -d subprojects/proxy-libintl-0.5 \
            < ${./patches/proxy-libintl-glib-library-name.patch}
        '';
      };
      kseexpr.dependencies = [ kf6.ki18n ];
      # The package configuration of libde265 matches find_package(LIBDE265)
      # once configurations are preferred, and it leaves the variables empty
      # that libheif reads, so libheif uses its own find module.
      libheif.cmakeFlags = [ "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=FALSE" ];
      ffmpeg = {
        nativeBuildInputs = lib.optional (android.abi == "x86_64") pkgs.nasm;
        platformFlags = [
          "--target-os=android"
          "--arch=${android.cpu}"
          "--sysroot=${android.sysroot}"
          "--enable-shared"
          "--disable-static"
        ];
      };
      mlt = {
        patches = [
          "${dependencyRecipes}/ext_mlt/0002-MLT-check-pointers-before-dereferencing.patch"
          "${dependencyRecipes}/ext_mlt/0004-Android-Add-an-option-to-skip-non-plugins-in-reposit.patch"
          "${dependencyRecipes}/ext_mlt/0011-android-Fix-export-table-for-FILE-arguments-with-NDK.patch"
          "${dependencyRecipes}/ext_mlt/0013-Remove-dependency-on-libavdevice.patch"
        ];
        dependencies = [ sdl2 ];
      };
    };
  };

  proxyLibintlSource = pkgs.fetchurl {
    url = "https://github.com/frida/proxy-libintl/archive/refs/tags/0.5.tar.gz";
    hash = "sha256-96HL11ebqvV1xm+dmftilemwaEoosJWWfP2heFdZUwM=";
  };

  # The .clip import links SQLite. Its symbols stay hidden in the plugin,
  # apart from the copy inside the SQL driver of Qt.
  sqlite =
    cmake "sqlite"
      {
        inherit (pkgs.sqlite) version meta;
        src = import ../sqlite-amalgamation.nix { inherit pkgs; };
      }
      {
        preConfigure = ''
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
      };

  fftw = cmake "fftw" pkgs.fftw {
    cmakeFlags = [
      "-DBUILD_SHARED_LIBS=OFF"
      "-DBUILD_TESTS=OFF"
      "-DENABLE_THREADS=ON"
    ]
    ++ lib.optionals (android.abi == "x86_64") [
      "-DENABLE_SSE=ON"
      "-DENABLE_SSE2=ON"
    ];
  };

  libintl =
    let
      revision = "ba1514607d02ce3711d828e784a7e9e2bb25aa84";
    in
    cmake "libintl-lite" {
      version = lib.substring 0 12 revision;
      src = pkgs.fetchurl {
        url = "https://github.com/j-jorge/libintl-lite/archive/${revision}.tar.gz";
        hash = "sha256-bP6TtjJMp1XattlfcMYXw6VqVVYN6C0EHF3A2rIjDO0=";
      };
      meta.license = lib.licenses.boost;
    } { };

  sdl2 =
    cmake "sdl2"
      {
        version = "2.32.10-krita-8babf29";
        src = pkgs.fetchurl {
          url = "https://github.com/sh-zam/SDL-android-glue/archive/8babf290ece99a58a5354d52775bf79063cf7cf5.tar.gz";
          hash = "sha256-LwOafmKYfFuCvHvkmxxszBOO5w2fLZMrQMy6EnoIAWg=";
        };
        meta.license = lib.licenses.zlib;
      }
      {
        nativeBuildInputs = [ pkgs.jdk17_headless ];
        cmakeFlags = [
          "-DBUILD_SHARED_LIBS=ON"
          "-DSDL_ANDROID_AUDIO_STRIPPED=ON"
          "-DSDL_HAPTIC=OFF"
          "-DSDL_JOYSTICK=OFF"
          "-DSDL_VIDEO=OFF"
          "-DSDL_SENSOR=OFF"
          "-DSDL_MISC=OFF"
          "-DSDL_POWER=OFF"
          "-DSDL_LOCALE=OFF"
          "-DSDL_FILESYSTEM=OFF"
          "-DINSTALL_JARS_PATH=${builtins.placeholder "out"}/jar"
          "-DANDROID_SDK=${android.sdkRoot}"
          "-DANDROID_JAVA_PLATFORM_API=android-${android.compileSdk}"
        ];
      };

  unwindstack =
    cmake "unwindstack"
      {
        version = "2022-01-13-284202f";
        src = pkgs.fetchurl {
          url = "https://github.com/getsentry/libunwindstack-ndk/archive/284202fb1e42dbeba6598e26ced2e1ec404eecd1.tar.gz";
          hash = "sha256-CifZGsRS5M+raWfMkjpT1TvUmtAXthagltkaI4K8us4=";
        };
        meta.license = lib.licenses.asl20;
      }
      {
        patches = [
          "${dependencyRecipes}/ext_libunwindstack-ndk/0001-Add-install-property-and-cmake-config-file.patch"
        ];
        preConfigure = "cd cmake";
      };
in
shared
// {
  inherit
    fftw
    libintl
    sdl2
    sqlite
    unwindstack
    ;
}
