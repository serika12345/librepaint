{ pkgs }:

let
  qt = pkgs.qt6;
  emscripten = pkgs.emscripten;

  # Qt reads EMSCRIPTEN_ROOT relative to EMSDK, including for downstream qt-cmake calls.
  emsdk = pkgs.runCommand "emsdk-layout-${emscripten.version}" { } ''
    mkdir -p "$out"
    ln -s ${emscripten}/share/emscripten "$out/emscripten"
    echo "EMSCRIPTEN_ROOT = 'emscripten'" > "$out/.emscripten"
  '';

  qtbase = pkgs.stdenv.mkDerivation {
    pname = "qtbase-wasm";
    inherit (qt.qtbase) src version;
    patches = [ ./qtbase-pointer-event.patch ];
    nativeBuildInputs = with pkgs; [
      cmake
      emscripten
      ninja
      perl
      python3
    ];
    strictDeps = true;
    dontStrip = true;
    EMSDK = emsdk;
    configurePhase = ''
      runHook preConfigure
      export EM_CACHE="$NIX_BUILD_TOP/emscripten-cache"
      mkdir build
      cd build
      ../configure -opensource -confirm-license -release -static -platform wasm-emscripten \
        -prefix "$out" -qt-host-path ${qt.qtbase} -nomake examples -nomake tests \
        -feature-thread -feature-wasm-exceptions -feature-wasm-jspi \
        -no-feature-dbus -no-feature-icu -no-feature-fontconfig -no-feature-zstd \
        -qt-pcre -qt-doubleconversion -qt-zlib -qt-libpng -qt-freetype -qt-harfbuzz \
        -- -DQT_AVOID_CMAKE_ARCHIVING_API=ON
      runHook postConfigure
    '';
    buildPhase = ''
      runHook preBuild
      cmake --build . --parallel "$NIX_BUILD_CORES"
      runHook postBuild
    '';
    installPhase = ''
      runHook preInstall
      cmake --install .
      runHook postInstall
    '';
  };

  prebuilder = pkgs.fetchFromGitHub {
    owner = "krita-port";
    repo = "krita-prebuilder";
    rev = "e4162534939a9dcd07a812032159e999313e7235";
    hash = "sha256-h30YAMzJfpoGFytBwGoJVH9p72r6mpo6IMysnk6unag=";
  };

  kde = pkgs.kdePackages;
  ecm = kde.extra-cmake-modules.overrideAttrs (old: {
    patches = (old.patches or [ ]) ++ [
      "${prebuilder}/patches/ecm/0001-skip-ELF-dtags-on-emscripten.patch"
    ];
  });
  mkTarget =
    {
      package,
      dependencies ? [ ],
      flags ? [ ],
      patches ? [ ],
      postPatch ? "",
      hostModules ? [ ],
    }:
    let
      prefixes = pkgs.lib.concatStringsSep ";" (map toString ([ qtbase ] ++ dependencies));
      hostPrefixes = pkgs.lib.concatStringsSep ";" (
        map toString (
          [
            qt.qtbase
            qt.qttools
          ]
          ++ hostModules
        )
      );
    in
    pkgs.stdenv.mkDerivation {
      pname = "${package.pname}-wasm";
      inherit (package) src version;
      inherit patches postPatch;
      nativeBuildInputs = with pkgs; [
        cmake
        emscripten
        ninja
        perl
        python3
        gettext
        pkg-config
      ];
      strictDeps = true;
      dontStrip = true;
      EMSDK = emsdk;
      configurePhase = ''
        runHook preConfigure
        export EM_CACHE="$NIX_BUILD_TOP/emscripten-cache"
        ${qtbase}/bin/qt-cmake -S . -B build -G Ninja \
          -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$out" \
          '-DCMAKE_C_FLAGS=-pthread -fwasm-exceptions' '-DCMAKE_CXX_FLAGS=-pthread -fwasm-exceptions' \
          '-DCMAKE_PREFIX_PATH=${prefixes}' '-DCMAKE_FIND_ROOT_PATH=${prefixes}' \
          '-DQT_ADDITIONAL_PACKAGES_PREFIX_PATH=${prefixes}' '-DQT_ADDITIONAL_HOST_PACKAGES_PREFIX_PATH=${hostPrefixes}' \
          -DQT_HOST_PATH=${qt.qtbase} -DQT_HOST_PATH_CMAKE_DIR=${qt.qtbase}/lib/cmake \
          -DQt6LinguistTools_DIR=${qt.qttools}/lib/cmake/Qt6LinguistTools \
          -DECM_DIR=${ecm}/share/ECM/cmake -DKF6_HOST_TOOLING=${pkgs.lib.getDev kde.kconfig}/lib/cmake \
          -DKDE_INSTALL_LIBDIR=lib -DKDE_INSTALL_USE_QT_SYS_PATHS=OFF \
          -DKF_IGNORE_PLATFORM_CHECK=ON -DKF_SKIP_PO_PROCESSING=ON \
          -DBUILD_TESTING=OFF -DBUILD_SHARED_LIBS=OFF -DBUILD_QCH=OFF \
          -DBUILD_PYTHON_BINDINGS=OFF -DBUILD_DESIGNERPLUGIN=OFF \
          ${pkgs.lib.escapeShellArgs flags}
        runHook postConfigure
      '';
      buildPhase = ''
        runHook preBuild
        cmake --build build --parallel "$NIX_BUILD_CORES"
        runHook postBuild
      '';
      installPhase = ''
        runHook preInstall
        cmake --install build
        runHook postInstall
      '';
    };

  kcoreaddons = mkTarget {
    package = kde.kcoreaddons;
    flags = [
      "-DKCOREADDONS_USE_QML=OFF"
      "-DUSE_DBUS=OFF"
      "-DENABLE_INOTIFY=OFF"
      "-DCMAKE_DISABLE_FIND_PACKAGE_UDev=ON"
    ];
    patches = map (name: "${prebuilder}/patches/kcoreaddons/${name}") [
      "0001-handle-failed-dladdr-check.patch"
      "0002-disable-host-process-operations-on-wasm.patch"
      "0003-report-unknown-browser-filesystem-type.patch"
    ];
  };
  kconfig = mkTarget {
    package = kde.kconfig;
    flags = [
      "-DKCONFIG_USE_QML=OFF"
      "-DUSE_DBUS=OFF"
    ];
    patches = [ ./kconfig-browser.patch ];
  };
  kwidgetsaddons = mkTarget {
    package = kde.kwidgetsaddons;
    patches = [
      "${prebuilder}/patches/kwidgetsaddons/0002-Report-MIME-editor-unavailable-without-process-API.patch"
    ];
  };
  kcodecs = mkTarget { package = kde.kcodecs; };
  kcompletion = mkTarget {
    package = kde.kcompletion;
    dependencies = [
      kcodecs
      kconfig
      kwidgetsaddons
    ];
  };
  kitemviews = mkTarget { package = kde.kitemviews; };
  kguiaddons = mkTarget {
    package = kde.kguiaddons;
    flags = [
      "-DWITH_X11=OFF"
      "-DWITH_WAYLAND=OFF"
      "-DUSE_DBUS=OFF"
      "-DBUILD_GEO_SCHEME_HANDLER=OFF"
    ];
    postPatch = ''
      substituteInPlace src/util/kurlhandler_p.cpp --replace-fail '#if defined(Q_OS_IOS)' '#if 1'
    '';
  };
  qtsvg = mkTarget { package = qt.qtsvg; };
  qtshadertools = mkTarget {
    package = qt.qtshadertools;
    hostModules = [ qt.qtshadertools ];
  };
  qmlHostModules = [
    qt.qtshadertools
    qt.qtdeclarative
  ];
  qtdeclarative = mkTarget {
    package = qt.qtdeclarative;
    dependencies = [
      qtshadertools
      qtsvg
    ];
    hostModules = qmlHostModules;
    flags = [
      "-DQT_BUILD_TESTS=OFF"
      "-DQT_BUILD_EXAMPLES=OFF"
      # Qt's generated QuickVectorImageGenerator umbrella includes <QtSvg/QtSvg>.
      "-DCMAKE_CXX_STANDARD_INCLUDE_DIRECTORIES=${qtsvg}/include"
    ];
  };
  qt5compat = mkTarget {
    package = qt.qt5compat;
    dependencies = [
      qtdeclarative
      qtshadertools
      qtsvg
    ];
    hostModules = qmlHostModules;
  };
  # KI18n uses GNU gettext's cache counter to switch languages in a running application.
  libintl = pkgs.stdenv.mkDerivation (attrs: {
    pname = "libintl-wasm";
    version = "0.22.5";
    src = pkgs.fetchurl {
      url = "mirror://gnu/gettext/gettext-${attrs.version}.tar.xz";
      sha256 = "fe10c37353213d78a5b83d48af231e005c4da84db5ce88037d88355938259640";
    };
    patches = [ "${prebuilder}/patches/gettext/0001-honor-LANGUAGE-on-Emscripten.patch" ];
    nativeBuildInputs = [ emscripten ];
    strictDeps = true;
    dontStrip = true;
    preConfigure = ''
      export EM_CACHE="$NIX_BUILD_TOP/emscripten-cache"
      export CC=emcc CXX=em++ AR=emar RANLIB=emranlib
      export CFLAGS="-O2 -pthread -fwasm-exceptions" CXXFLAGS="-O2 -pthread -fwasm-exceptions"
      cd gettext-runtime
    '';
    configureFlags = [
      "--host=wasm32-unknown-emscripten"
      "--disable-shared"
      "--enable-static"
      "--with-included-gettext"
      "--enable-nls"
    ];
    makeFlags = [
      "-C"
      "intl"
    ];
    enableParallelBuilding = true;
  });
  ki18n = mkTarget {
    package = kde.ki18n;
    dependencies = [
      qtdeclarative
      qtshadertools
      qtsvg
    ];
    hostModules = qmlHostModules;
    patches = [
      "${prebuilder}/patches/ki18n/0002-probe-gettext-counter-without-ELF-linker-flags.patch"
    ];
    flags = [
      "-DLibIntl_INCLUDE_DIRS=${libintl}/include"
      "-DLibIntl_LIBRARIES=${libintl}/lib/libintl.a"
      "-DLibIntl_SYMBOL_FOUND=FALSE"
    ];
  };
  kcolorscheme = mkTarget {
    package = kde.kcolorscheme;
    hostModules = qmlHostModules;
    dependencies = [
      kconfig
      kguiaddons
      ki18n
      qtdeclarative
      qtshadertools
      qtsvg
    ];
    patches = [
      "${prebuilder}/patches/kcolorscheme/0001-Discover-Qt-GuiPrivate-for-static-consumers.patch"
    ];
  };
  dependencies = pkgs.symlinkJoin {
    name = "librepaint-wasm-dependencies";
    paths = [
      qtbase
      qtsvg
      qtshadertools
      qtdeclarative
      qt5compat
      kconfig
      kcoreaddons
      kwidgetsaddons
      kcodecs
      kcompletion
      kitemviews
      kguiaddons
      libintl
      ki18n
      kcolorscheme
    ];
    nativeBuildInputs = [ pkgs.makeWrapper ];
    postBuild = ''
      makeWrapper ${qtbase}/bin/qt-cmake "$out/bin/wasm-qt-cmake" \
        --set EMSDK ${emsdk} \
        --prefix PATH : ${
          pkgs.lib.makeBinPath [
            pkgs.cmake
            pkgs.ninja
            emscripten
            pkgs.gettext
          ]
        } \
        --add-flags "-G Ninja -DCMAKE_PREFIX_PATH=$out -DCMAKE_FIND_ROOT_PATH=$out" \
        --add-flags "-DQT_ADDITIONAL_PACKAGES_PREFIX_PATH=$out -DQT_HOST_PATH=${qt.qtbase}" \
        --add-flags "'-DQT_ADDITIONAL_HOST_PACKAGES_PREFIX_PATH=${qt.qtshadertools};${qt.qtdeclarative};${qt.qttools}'" \
        --add-flags "-DECM_DIR=${ecm}/share/ECM/cmake -DKF6_HOST_TOOLING=${pkgs.lib.getDev kde.kconfig}/lib/cmake"
    '';
  };
in
{
  inherit dependencies;
  probes =
    pkgs.runCommand "librepaint-wasm-sdk-probes"
      {
        nativeBuildInputs = with pkgs; [
          cmake
          ninja
          emscripten
          (python3.withPackages (ps: [ ps.polib ]))
        ];
      }
      ''
        export EM_CACHE="$NIX_BUILD_TOP/emscripten-cache"
        cp -R --no-preserve=mode ${prebuilder} prebuilder
        fixturePrefix="$PWD/prebuilder/build/i18n-jspi/install"
        mkdir -p "$fixturePrefix"
        ln -s ${pkgs.gettext} "$fixturePrefix/host"
        ln -s ${dependencies} "$fixturePrefix/target"
        python3 prebuilder/scripts/i18n-fixtures.py
        for probe in smoke smoke-event-loops smoke-i18n; do
          source="${prebuilder}/tests/$probe"
          args=()
          if [[ $probe == smoke-i18n ]]; then
            args+=("-DI18N_PREFIX=$fixturePrefix" "-DCATALOGS=$PWD/prebuilder/build/i18n/fixtures")
          fi
          ${dependencies}/bin/wasm-qt-cmake -S "$source" -B "$probe" -DCMAKE_BUILD_TYPE=Release "''${args[@]}"
          cmake --build "$probe" --parallel "$NIX_BUILD_CORES"
          mkdir -p "$out/$probe"
          cp "$probe"/*.js "$probe"/*.wasm "$source/index.html" "$out/$probe/"
        done
        cp smoke-i18n/sdk-i18n.data "$out/smoke-i18n/"
        mkdir -p "$out/bin" "$out/share/licenses"
        cp ${prebuilder}/LICENSE "$out/share/licenses/krita-prebuilder"
        substitute ${prebuilder}/scripts/test-browser-probe.py "$out/bin/test-browser-probe" \
          --replace-fail '#!/usr/bin/env python3' '#!${pkgs.python3}/bin/python3' \
          --replace-fail 'ROOT / "build/tmp"' 'Path(tempfile.gettempdir())'
        chmod +x "$out/bin/test-browser-probe"
      '';
}
