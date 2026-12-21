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
    pkgs.SDL2
    pkgs.sqlite
    pkgs.zug
    runtimePyQt
    pkgs.qt6.qtmultimedia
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
    mlt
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

  librepaintUnwrapped = pkgs.stdenv.mkDerivation {
    pname = "librepaint-linux-unwrapped";
    version = "1.0.3";

    src = source;

    inherit nativeBuildInputs buildInputs;
    outputs = [
      "out"
      "dev"
    ];
    dontWrapQtApps = true;

    # Krita's CMake helpers replace PYTHONPATH while probing SIP.  Keep the
    # Nix Python modules visible, as in nixpkgs' krita-unwrapped recipe.
    postPatch = ''
      substituteInPlace cmake/modules/FindSIP.cmake \
        --replace-fail 'PYTHONPATH=''${_pyqt5_python_path}' 'PYTHONPATH=${pythonPath}'
      substituteInPlace cmake/modules/SIPMacros.cmake \
        --replace-fail 'PYTHONPATH=''${_krita_python_path}' 'PYTHONPATH=${pythonPath}'

      substituteInPlace plugins/impex/jp2/jp2_converter.cc \
        --replace-fail '<openjpeg.h>' '<${pkgs.openjpeg.incDir}/openjpeg.h>'
    '';

    cmakeBuildType = "RelWithDebInfo";
    cmakeFlags = [
      "-DLIBREPAINT_CHANNEL:STRING=release"
      "-DALLOW_UNSTABLE=QT6"
      "-DBUILD_KRITA_QT_DESIGNER_PLUGINS=OFF"
      "-DBUILD_WITH_QT6=ON"
      "-DCMAKE_REQUIRE_FIND_PACKAGE_SQLite3=TRUE"
    ];

    postInstall = ''
      rm -f "$out/bin/krita_version" "$out/bin/kritarunner"
    '';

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
in
{
  inherit librepaintGmic librepaintUnwrapped;

  librepaint = pkgs.symlinkJoin {
    pname = "librepaint-linux";
    inherit (librepaintUnwrapped) version buildInputs;

    meta = librepaintUnwrapped.meta // {
      mainProgram = "LibrePaint";
    };

    nativeBuildInputs = [
      pkgs.qt6.wrapQtAppsHook
      pkgs.wrapGAppsHook3
    ];

    # Use the FFmpeg that nixpkgs' MLT is pinned to, so the closure carries one
    # FFmpeg.
    paths = [
      librepaintUnwrapped
      librepaintGmic
      (lib.getBin pkgs.ffmpeg_8)
    ];

    # This is intentionally the same runtime wrapper as nixpkgs' Krita
    # package.  It keeps the desktop, GLib, Qt, Python, and plugin discovery
    # environment intact without copying dependency trees into the output.
    postBuild = ''
      mv "$out/bin/krita" "$out/bin/LibrePaint"

      # symlinkJoin links these files to the immutable unwrapped output.  Replace
      # them with local copies before adjusting the LibrePaint launch metadata.
      desktopFile="$out/share/applications/io.github.serika12345.librepaint.desktop"
      appStreamFile="$out/share/metainfo/io.github.serika12345.librepaint.appdata.xml"
      rm "$desktopFile" "$appStreamFile"
      cp "${librepaintUnwrapped}/share/applications/io.github.serika12345.librepaint.desktop" "$desktopFile"
      cp "${librepaintUnwrapped}/share/metainfo/io.github.serika12345.librepaint.appdata.xml" "$appStreamFile"

      substituteInPlace "$desktopFile" \
        --replace-fail "Exec=krita %F" "Exec=LibrePaint %F"
      substituteInPlace "$appStreamFile" \
        --replace-fail "<binary>krita</binary>" "<binary>LibrePaint</binary>"

          gappsWrapperArgsHook
          wrapQtApp "$out/bin/LibrePaint" \
            "''${gappsWrapperArgs[@]}" \
            --prefix PATH : "${lib.makeBinPath [ pkgs.ffmpeg_8 ]}" \
            --prefix PYTHONPATH : "${runtimePythonPath}" \
            --set FONTCONFIG_FILE "${pkgs.fontconfig.out}/etc/fonts/fonts.conf" \
            --set KRITA_PLUGIN_PATH "$out/lib/kritaplugins"
    '';

    passthru = {
      inherit librepaintGmic librepaintUnwrapped;
      linuxDependencyMembers = librepaintUnwrapped.linuxDependencyMembers;
    };
  };
}
