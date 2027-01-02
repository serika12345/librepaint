{
  pkgs,
  source,
}:

let
  inherit (pkgs) lib;
  pyqtPython = import ../pyqt6.nix {
    inherit lib;
    python = pkgs.python3;
  };
  pythonPackages = pyqtPython.pkgs;

  # PyQt6 6.12.0 matches Qt 6.12.0 and is built by nix/pyqt6.nix with only the
  # bindings the Python plugins import; nixpkgs still has 6.11.0. Remove
  # nix/pyqt6.nix when nixpkgs packages 6.12.0.
  runtimePyQt = pythonPackages.pyqt6;

  # The package ships and links one FFmpeg, limited to the codec allowlist of
  # nix/ffmpeg/codec-allowlist.json; MLT is built against it.
  ffmpeg = pkgs.callPackage ../ffmpeg/desktop.nix { };
  # SDL3's PipeWire backend and the zenity it runs for message boxes both
  # reach PipeWire, whose FFmpeg plugin carries nixpkgs' ffmpeg-headless with
  # x264 and Xvid; zenity does so through GTK 4, GStreamer and OpenAL.
  # LibrePaint uses SDL for MLT's audio output only, so SDL plays audio
  # through PulseAudio or ALSA, which PipeWire systems also serve, and its
  # message boxes fall back to X11 when this zenity fails.
  SDL2 = pkgs.SDL2.override {
    sdl3 = pkgs.sdl3.override {
      pipewireSupport = false;
      zenity = pkgs.writeShellScriptBin "zenity" "exit 1";
    };
  };
  mlt = pkgs.callPackage ../mlt-desktop.nix { inherit ffmpeg SDL2; };

  # Started from nixpkgs' krita-unwrapped recipe, reduced to the libraries the
  # LibrePaint CMake files find. It is shared with linux-dependencies so that
  # the source-independent closure can be fetched or built before the
  # LibrePaint source changes.
  nativeBuildInputs = [
    pkgs.cmake
    pkgs.kdePackages.extra-cmake-modules
    pkgs.pkg-config
    pythonPackages.sip
    pkgs.qt6.qttools
    pkgs.qt6.wrapQtAppsHook
  ];

  buildInputs = [
    pkgs.boost
    pkgs.libraw
    pkgs.fftw
    pkgs.eigen_5
    pkgs.exiv2
    pkgs.fribidi
    pkgs.lcms2
    pkgs.gsl
    pkgs.openexr
    pkgs.lager
    pkgs.libaom
    pkgs.libheif

    pkgs.giflib
    pkgs.libjxl
    pkgs.openjpeg
    pkgs.opencolorio
    pkgs.xsimd
    pkgs.curl
    pkgs.immer
    pkgs.kseexpr
    pkgs.libmypaint
    pkgs.libunibreak
    pkgs.libwebp
    SDL2
    pkgs.sqlite
    pkgs.zug
    runtimePyQt
    mlt
  ]
  ++ (with pkgs.kdePackages; [
    breeze-icons
    kcolorscheme
    kcompletion
    kconfig
    kcoreaddons
    kcrash
    kguiaddons
    ki18n
    kitemviews
    kwidgetsaddons
    poppler
    quazip
    libkdcraw
  ]);

  pythonPath = pythonPackages.makePythonPath [
    pythonPackages.sip
    pythonPackages.setuptools
  ];
  runtimePythonPath = lib.makeSearchPath pythonPackages.python.sitePackages [
    runtimePyQt
    pythonPackages.pyqt6-sip
    pythonPackages.dbus-python
  ];

  productCmakeFlags = [
    "-DALLOW_UNSTABLE=QT6"
    "-DBUILD_KRITA_QT_DESIGNER_PLUGINS=OFF"
    "-DBUILD_WITH_QT6=ON"
    "-DKDE_INSTALL_QMLDIR=lib/qt-6/qml"
    "-DKRITA_REQUIRE_DISTRIBUTION_FEATURES=ON"
    # The official Krita packages bundle the Breeze color schemes.
    "-DFOUNDATION_BUILD=ON"
  ];

  librepaintUnwrapped = pkgs.stdenv.mkDerivation {
    pname = "librepaint-linux-unwrapped";
    version = import ../version.nix;

    src = source;

    inherit nativeBuildInputs buildInputs;
    outputs = [
      "out"
      "dev"
    ];
    dontWrapQtApps = true;

    # The SIP helpers of cmake/modules pass PYTHONPATH to the binding
    # generators, as the development shell does.
    PYTHONPATH = pythonPath;

    cmakeBuildType = "RelWithDebInfo";
    cmakeFlags = [ "-DLIBREPAINT_CHANNEL:STRING=release" ] ++ productCmakeFlags;

    # The incremental build configures with the same product flags and the
    # same build type; the development shell writes them to a file.
    passthru.productCmakeFlags = productCmakeFlags ++ [ "-DCMAKE_BUILD_TYPE=RelWithDebInfo" ];

    passthru.linuxDependencyMembers =
      nativeBuildInputs
      ++ buildInputs
      ++ [
        pkgs.wrapGAppsHook3
      ];

    meta = {
      description = "LibrePaint digital painting application for Linux";
      homepage = "https://github.com/serika12345/librepaint";
      license = lib.licenses.gpl3Only;
      mainProgram = "krita";
      platforms = lib.platforms.linux;
    };
  };

  # The upstream Krita wrapper includes G'MIC by default.  Override only its
  # Krita build input so its ABI follows this source build while retaining the
  # source, flags, and dependency recipe from nixpkgs.
  librepaintGmic = pkgs.krita-plugin-gmic.override {
    krita-unwrapped = librepaintUnwrapped;
  };

  # The Qt plugins beyond qtbase that upstream Krita's image carries: the
  # image formats of Qt Image Formats and KImageFormats, through which
  # QImageReader reads patterns and reference images, and the Fcitx 5 input
  # method. The wrapper adds their plugin paths, so the application does not
  # rebuild for them.
  runtimeQtPlugins = [
    pkgs.qt6.qtimageformats
    (import ../kimageformats.nix { inherit (pkgs) lib kdePackages; })
    pkgs.qt6Packages.fcitx5-qt
  ];

  # The libraries that LibrePaint loads carry translation catalogs, which the
  # application looks up next to its own below share/locale, as in upstream
  # Krita's image, whose dependencies share one prefix.
  # buildInputs holds the dev outputs of the libraries, and the catalogs are in
  # their out outputs. Each language directory is a real directory, so that
  # symlinkJoin merges it with the application's.
  dependencyLocales =
    pkgs.runCommand "librepaint-linux-dependency-locales"
      {
        localeSources = map (input: input.out or input) (
          librepaintUnwrapped.buildInputs ++ runtimeQtPlugins ++ [ pkgs.kdePackages.karchive ]
        );
      }
      ''
        mkdir -p "$out/share/locale"
        for source in $localeSources; do
          if test -d "$source/share/locale"; then
            cp -rsf --no-preserve=mode "$source/share/locale/." "$out/share/locale/"
          fi
        done
      '';
in
{
  inherit librepaintGmic librepaintUnwrapped;

  librepaint = pkgs.symlinkJoin {
    pname = "librepaint-linux";
    inherit (librepaintUnwrapped) version;
    buildInputs = librepaintUnwrapped.buildInputs ++ runtimeQtPlugins;

    meta = librepaintUnwrapped.meta // {
      mainProgram = "LibrePaint";
    };

    nativeBuildInputs = [
      pkgs.qt6.wrapQtAppsHook
      pkgs.wrapGAppsHook3
    ];

    # Ship the FFmpeg that MLT links, so the closure carries one FFmpeg.
    paths = [
      librepaintUnwrapped
      librepaintGmic
      dependencyLocales
      (lib.getBin ffmpeg)
    ];

    # This is intentionally the same runtime wrapper as nixpkgs' Krita
    # package.  It keeps the desktop, GLib, Qt, Python, and plugin discovery
    # environment intact without copying dependency trees into the output.
    postBuild = ''
      gappsWrapperArgsHook
      wrapQtApp "$out/bin/LibrePaint" \
        "''${gappsWrapperArgs[@]}" \
        --prefix PATH : "${lib.makeBinPath [ ffmpeg ]}" \
        --prefix PYTHONPATH : "${runtimePythonPath}" \
        --set FONTCONFIG_FILE "${pkgs.fontconfig.out}/etc/fonts/fonts.conf" \
        --set KRITA_PLUGIN_PATH "$out/lib/kritaplugins"
    '';

    passthru = {
      inherit
        ffmpeg
        librepaintGmic
        librepaintUnwrapped
        mlt
        ;
      linuxDependencyMembers = librepaintUnwrapped.linuxDependencyMembers;
    };
  };
}
