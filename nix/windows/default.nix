{
  pkgs,
  hostPkgs,
  source,
  auditWindowsPackage,
}:

let
  inherit (pkgs) lib;
  buildPkgs = pkgs.buildPackages;
  incrementalPlatform = "windows";
  librepaintUnwrapped = (
    import ./krita.nix {
      inherit
        pkgs
        hostPkgs
        source
        ;
    }
  );
  incrementalDiscardedHooks = [
    "preUnpack"
    "postUnpack"
    "prePatch"
    "postPatch"
    "preConfigure"
    "postConfigure"
    "preBuild"
    "postBuild"
    "preInstall"
    "postInstall"
    "preFixup"
    "postFixup"
    "preInstallCheck"
    "postInstallCheck"
  ];
  # The incremental tree builds the default development channel; the release
  # channel belongs to the packaged derivation only.
  windowsCmakeFlags =
    lib.filter (flag: flag != "-DLIBREPAINT_CHANNEL:STRING=release") librepaintUnwrapped.cmakeFlags
    ++ [
      "-DCMAKE_BUILD_TYPE:STRING=Release"
      "-DCMAKE_SYSTEM_NAME:STRING=Windows"
      "-DCMAKE_C_COMPILER:FILEPATH=${pkgs.stdenv.cc}/bin/${pkgs.stdenv.cc.targetPrefix}gcc"
      "-DCMAKE_CXX_COMPILER:FILEPATH=${pkgs.stdenv.cc}/bin/${pkgs.stdenv.cc.targetPrefix}g++"
      "-DCMAKE_AR:FILEPATH=${pkgs.stdenv.cc.bintools.bintools}/bin/${pkgs.stdenv.cc.targetPrefix}ar"
      "-DCMAKE_RANLIB:FILEPATH=${pkgs.stdenv.cc.bintools.bintools}/bin/${pkgs.stdenv.cc.targetPrefix}ranlib"
      "-DCMAKE_RC_COMPILER:FILEPATH=${pkgs.stdenv.cc.bintools.bintools}/bin/${pkgs.stdenv.cc.targetPrefix}windres"
      "-DCMAKE_STRIP:FILEPATH=${pkgs.stdenv.cc.bintools.bintools}/bin/${pkgs.stdenv.cc.targetPrefix}strip"
    ];
  windowsCmakeFlagsFile = buildPkgs.writeText "librepaint-windows-cmake-flags" (
    lib.concatStringsSep "\n" windowsCmakeFlags + "\n"
  );
  windowsConfigIdentity = builtins.hashString "sha256" (
    builtins.toJSON {
      cmakeFlags = windowsCmakeFlags;
      buildPreparer = toString librepaintUnwrapped.buildPreparer;
    }
  );
  incrementalEnv = librepaintUnwrapped.overrideAttrs (
    old:
    {
      pname = "librepaint-windows-incremental-env";
      version = "1";
      src = null;
      patches = [ ];
      nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [ buildPkgs.ccache ];
      dontUnpack = true;
      phases = [ "installPhase" ];
      installPhase = ''
        mkdir -p "$out"
      '';
      doInstallCheck = false;
    }
    // lib.genAttrs incrementalDiscardedHooks (_hook: "")
  );
  librepaintGmic =
    (pkgs.krita-plugin-gmic.override {
      cmake = buildPkgs.cmake;
      fftw = pkgs.fftw;
      krita-unwrapped = librepaintUnwrapped;
      kdePackages = librepaintUnwrapped.windowsGmicKdePackages;
      qt6 = librepaintUnwrapped.windowsGmicQtPackages;
    }).overrideAttrs
      (old: {
        # G'MIC's curl support downloads filters from URLs as part of its command
        # language.  The portable application ships its local filter set only.
        buildInputs = lib.filter (input: lib.getName input != "curl") (old.buildInputs or [ ]) ++ [
          pkgs.windows.pthreads
        ];
        cmakeFlags = (old.cmakeFlags or [ ]) ++ [ "-DENABLE_CURL=OFF" ];
      });
  pythonVersion = librepaintUnwrapped.windowsPython.pythonVersion;
  pythonCompactVersion = lib.replaceStrings [ "." ] [ "" ] pythonVersion;
  pythonSitePackages = librepaintUnwrapped.windowsPython.sitePackages;
  portableRuntimeDependencies = librepaintUnwrapped.windowsRuntimeDependencies ++ [
    librepaintGmic
    (lib.getBin pkgs.libjxl)
    (lib.getLib pkgs.libogg)
    # MLT imports libdl.dll and its SDL2 module imports SDL2.dll.  PE
    # imports carry no store references, and sdl2-compat installs its DLL
    # in the dev output, so name both as roots.
    pkgs.windows.dlfcn
    (lib.getDev pkgs.SDL2)
  ];

  # Windows PE import tables retain DLL names rather than Nix store paths.
  # Keep the declared runtime inputs as closure roots, then copy their target
  # DLLs next to the executable for a distributable directory.
  runtimeClosure = buildPkgs.closureInfo {
    rootPaths = [ librepaintUnwrapped ] ++ portableRuntimeDependencies;
  };

  librepaint =
    buildPkgs.runCommand "librepaint-windows-${librepaintUnwrapped.version}"
      {
        nativeBuildInputs = [
          buildPkgs.coreutils
          buildPkgs.diffutils
          buildPkgs.findutils
          buildPkgs.gnugrep
          buildPkgs.gnused
          buildPkgs.python3
          buildPkgs.zip
        ];
      }
      ''
        cp -a ${librepaintUnwrapped}/. "$out"
        chmod -R u+w "$out"
        cp -aL ${librepaintGmic}/. "$out/"
        chmod -R u+w "$out"
        mkdir -p "$out/bin/plugins" "$out/bin/qml" "$out/bin/translations"
        mkdir -p "$out/lib/site-packages" "$out/python"
        fontStorePaths="$TMPDIR/font-store-paths"
        : > "$fontStorePaths"

        # The unwrapped result links shared libraries from its Nix closure into
        # bin.  Resolve these links before assembling the portable tree.
        while IFS= read -r -d "" link; do
          target="$(readlink -f "$link")"
          rm "$link"
          cp "$target" "$link"
        done < <(find "$out/bin" -maxdepth 1 -type l -print0)

        copy_dll() {
          sourceDll="$1"
          targetDll="$out/bin/$(basename "$sourceDll")"

          if test -e "$targetDll"; then
            cmp --silent "$sourceDll" "$targetDll"
          else
            cp "$sourceDll" "$targetDll"
          fi
        }

        while IFS= read -r storePath; do
          if test "$storePath" = ${lib.escapeShellArg (toString librepaintUnwrapped)}; then
            continue
          fi

          if test -d "$storePath/bin"; then
            while IFS= read -r -d "" dll; do
              copy_dll "$dll"
            done < <(find -L "$storePath/bin" -maxdepth 1 -type f -iname '*.dll' -print0)
          fi

          qtPlugins="$storePath/lib/qt-6/plugins"
          if test -d "$qtPlugins"; then
            while IFS= read -r -d "" plugin; do
              relativePlugin="''${plugin#"$qtPlugins"/}"
              targetPlugin="$out/bin/plugins/$relativePlugin"
              mkdir -p "$(dirname "$targetPlugin")"
              if test -e "$targetPlugin"; then
                cmp --silent "$plugin" "$targetPlugin"
              else
                cp "$plugin" "$targetPlugin"
              fi
            done < <(find -L "$qtPlugins" -type f -iname '*.dll' -print0)
          fi

          qtQml="$storePath/lib/qt-6/qml"
          if test -d "$qtQml"; then
            chmod -R u+w "$out/bin/qml"
            cp -aL "$qtQml"/. "$out/bin/qml/"
            chmod -R u+w "$out/bin/qml"
          fi

          qtTranslations="$storePath/share/qt-6/translations"
          if test -d "$qtTranslations"; then
            chmod -R u+w "$out/bin/translations"
            cp -aL "$qtTranslations"/. "$out/bin/translations/"
            chmod -R u+w "$out/bin/translations"
          fi

          if test -d "$storePath/lib/mlt-7"; then
            mkdir -p "$out/lib/mlt-7"
            chmod -R u+w "$out/lib/mlt-7"
            cp -aL "$storePath/lib/mlt-7"/. "$out/lib/mlt-7/"
            chmod -R u+w "$out/lib/mlt-7"
          fi
          if test -d "$storePath/share/mlt-7"; then
            mkdir -p "$out/share/mlt-7"
            chmod -R u+w "$out/share/mlt-7"
            cp -aL "$storePath/share/mlt-7"/. "$out/share/mlt-7/"
            chmod -R u+w "$out/share/mlt-7"
          fi
          if test -d "$storePath/share/poppler"; then
            mkdir -p "$out/share/poppler"
            chmod -R u+w "$out/share/poppler"
            cp -aL "$storePath/share/poppler"/. "$out/share/poppler/"
            chmod -R u+w "$out/share/poppler"
          fi

          packageSite="$storePath/${pythonSitePackages}"
          if test -d "$packageSite" \
            && test -n "$(find -L "$packageSite" -type f -iname '*.pyd' -print -quit)"; then
            chmod -R u+w "$out/lib/site-packages"
            cp -aL "$packageSite"/. "$out/lib/site-packages/"
            chmod -R u+w "$out/lib/site-packages"
          fi

          if test -d "$storePath/etc/fonts" && ! test -e "$out/etc/fonts/fonts.conf"; then
            mkdir -p "$out/etc"
            cp -aL "$storePath/etc/fonts" "$out/etc/"
            chmod -R u+w "$out/etc/fonts"
          fi
          if test -d "$storePath/etc/fonts" \
            && test -d "$storePath/share/fontconfig" \
            && ! test -e "$out/share/fontconfig"; then
            mkdir -p "$out/share"
            cp -aL "$storePath/share/fontconfig" "$out/share/"
          fi

          # Fonts named by Fontconfig's generated configuration are Nix store
          # paths.  Preserve those fonts in the portable tree and rewrite the
          # configuration after the closure scan below.
          if test -d "$storePath/share/fonts"; then
            printf '%s\n' "$storePath" >> "$fontStorePaths"
          fi

          # The MinGW compiler package keeps its runtime DLLs under the target
          # triple rather than directly in bin.
          while IFS= read -r -d "" dll; do
            copy_dll "$dll"
          done < <(
            find -L "$storePath" -type f -iname '*.dll' \
              ! -path '*/qt-6/plugins/*' \
              ! -path '*/qt-6/qml/*' \
              ! -path '*/kritaplugins/*' \
              -print0
          )
        done < ${runtimeClosure}/store-paths

        cp ${pkgs.ffmpeg}/bin/ffmpeg.exe "$out/bin/ffmpeg.exe"
        cp ${pkgs.ffmpeg}/bin/ffprobe.exe "$out/bin/ffprobe.exe"

        pythonStdlib=${librepaintUnwrapped.windowsPython}/lib/python${pythonVersion}
        (
          cd "$pythonStdlib"
          find . -type f \
            ! -path './site-packages/*' \
            ! -path './lib-dynload/*' \
            ! -path './test/*' \
            ! -path '*/test/*' \
            ! -path '*/tests/*' \
            ! -iname '*.pyd' \
            -print \
            | LC_ALL=C sort \
            | zip -X -9 "$out/python/python${pythonCompactVersion}.zip" -@
        )
        while IFS= read -r -d "" extension; do
          case "$(basename "$extension")" in
            _test* | *_test.* | _xxtestfuzz.*) continue ;;
          esac
          cp "$extension" "$out/python/$(basename "$extension")"
        done < <(
          find -L ${librepaintUnwrapped.windowsPython} -type f -iname '*.pyd' \
            ! -path '*/site-packages/*' -print0
        )

        for pythonPackage in ${lib.escapeShellArgs (map toString librepaintUnwrapped.windowsPythonPackages)}; do
          packageSite="$pythonPackage/${pythonSitePackages}"
          if test -d "$packageSite"; then
            chmod -R u+w "$out/lib/site-packages"
            cp -aL "$packageSite"/. "$out/lib/site-packages/"
            chmod -R u+w "$out/lib/site-packages"
          fi
        done

        fontConfig="$out/etc/fonts/fonts.conf"
        if test -f "$fontConfig"; then
          while IFS= read -r storePath; do
            if grep -Fq "<dir>$storePath</dir>" "$fontConfig"; then
              fontPackage="$(basename "$storePath")"
              bundlePath="../../share/fonts/$fontPackage"
              mkdir -p "$out/share/fonts/$fontPackage"
              cp -aL "$storePath/share/fonts"/. "$out/share/fonts/$fontPackage/"
              sed -i \
                "s|<dir>$storePath</dir>|<dir prefix=\"relative\">$bundlePath</dir>|g" \
                "$fontConfig"
            fi
          done < "$fontStorePaths"
          sed -i \
            -e 's|<include ignore_missing="yes">/etc/fonts/conf.d</include>|<include ignore_missing="yes" prefix="relative">conf.d</include>|' \
            -e '\|<cachedir>/var/cache/fontconfig</cachedir>|d' \
            "$fontConfig"
          rm -f "$out/etc/fonts/conf.d/README"
        fi

        # Eigen's MinGW LAPACK helper imports eigen_blas.dll while the package
        # installs the same binary with a Unix-style lib prefix. Publish runtime name.
        if test -f "$out/bin/libeigen_blas.dll"; then
          mv "$out/bin/libeigen_blas.dll" "$out/bin/eigen_blas.dll"
        fi
        if test -f "$out/bin/libogg.dll"; then
          cp "$out/bin/libogg.dll" "$out/bin/ogg.dll"
        fi

        # krita/CMakeLists.txt installs the shell extension icons into installer/
        # on Windows whatever KRITA_INSTALL_NSIS_INSTALLER says.
        rm -rf \
          "$out/bin/plugins/qmltooling" \
          "$out/bin/qml/Qt/test" \
          "$out/bin/qml/QtTest" \
          "$out/include" \
          "$out/installer"
        rm -f \
          "$out/bin/Qt6QuickTest.dll" \
          "$out/bin/Qt6Test.dll" \
          "$out/lib/site-packages/PyQt6/QtTest.pyd"
        find "$out/bin" -maxdepth 1 -type f \
          \( -iname '_test*.dll' -o -iname '_*_test*.dll' \
             -o -iname '_xxtestfuzz*.dll' \) \
          -delete
        find "$out" -type f \
          \( -iname '*.a' -o -iname '*.cmake' -o -iname '*.la' \
             -o -iname '*.pc' -o -iname '*.prl' \) \
          -delete

        cat > "$out/bin/qt.conf" <<'EOF'
        [Paths]
        Prefix=..
        Plugins=bin/plugins
        Qml2Imports=bin/qml
        QmlImports=bin/qml
        Translations=bin/translations
        EOF

        test -x "$out/bin/LibrePaint.exe"
        test -f "$out/bin/krita.dll"
        test -f "$out/bin/qt.conf"
        test -d "$out/bin/plugins/platforms"
        test -f "$out/etc/fonts/fonts.conf"
        test -z "$(find "$out" -type l -print -quit)"
        ${buildPkgs.python3}/bin/python3 ${auditWindowsPackage} "$out" \
          --objdump ${pkgs.stdenv.cc.bintools.bintools}/bin/${pkgs.stdenv.cc.targetPrefix}objdump
      '';

  librepaintArchive =
    buildPkgs.runCommand "librepaint-windows-archive-${librepaintUnwrapped.version}"
      {
        nativeBuildInputs = [
          buildPkgs.coreutils
          buildPkgs.findutils
          buildPkgs.python3
          buildPkgs.zip
        ];
      }
      ''
        mkdir -p "$out"
        archive="$out/LibrePaint-${librepaintUnwrapped.version}-x86_64-windows.zip"
        cd ${librepaint}
        find . -print | LC_ALL=C sort | zip -X -9 "$archive" -@

        # Shortcuts in the root of the extracted folder start the application,
        # and start it in the Animation and Minimal workspaces.
        shortcuts="$(mktemp -d)"
        cd "$shortcuts"
        makeShortcut() {
          local name="$1"
          shift
          python3 ${../../scripts/platform/make-windows-shortcut.py} "$name" 'bin\LibrePaint.exe' -- "$@"
          touch -d @1 "$name"
        }
        makeShortcut LibrePaint.lnk
        makeShortcut LibrePaint-animation.lnk --workspace Animation
        makeShortcut LibrePaint-minimal.lnk --workspace Minimal
        find . -name '*.lnk' -print | LC_ALL=C sort | zip -X -9 "$archive" -@
      '';

  # The prebuilt Krita shell extension (thumbnails and properties of .kra,
  # .krz and .ora in Explorer), as published by the Krita project. Only the
  # two DLLs and the MIT license text are taken from it; the NSIS helper
  # scripts live in packaging/windows/installer with LibrePaint names.
  shellExtensionArchive = buildPkgs.fetchurl {
    url = "https://files.kde.org/krita/build/dependencies/krita-nsis-v1.2.4d.zip";
    sha256 = "163a7fa0a6b36fdaf2447042780965346f746ca5fed8237e51b2f08e53c4cd4f";
  };

  # Explorer thumbnails of .procreate and .clip files: COM servers that hand
  # Explorer the PNG that the other application stored inside the document.
  # The libraries and the C++ runtime are linked statically, so Explorer loads
  # no further DLL from the installation. The readers are tested on the build
  # host first.
  mkThumbnailProvider =
    {
      format,
      source,
      buildTools ? [ ],
      libraries ? [ ],
      test,
      flags,
    }:
    pkgs.stdenv.mkDerivation {
      pname = "librepaint-${format}-thumbnail";
      inherit (librepaintUnwrapped) version;
      src = ../../packaging/windows/thumbnails;
      depsBuildBuild = [ buildPkgs.stdenv.cc ] ++ buildTools;
      nativeBuildInputs = [ buildPkgs.python3 ];
      buildInputs = libraries;
      dontConfigure = true;
      buildPhase = ''
        runHook preBuild
        mkdir test-run
        ${test}
        $CXX -std=c++17 -O2 -Wall -Werror -shared -static -static-libgcc -static-libstdc++ \
          -DUNICODE -D_UNICODE -I. StoredThumbnailServer.cpp ${source}.cpp ${source}.def \
          ${flags} -lole32 -luuid -lwindowscodecs -lgdi32 \
          -o librepaint-${format}-thumbnail64.dll
        runHook postBuild
      '';
      installPhase = ''
        runHook preInstall
        install -Dm644 -t "$out" librepaint-${format}-thumbnail64.dll
        runHook postInstall
      '';
    };
  procreateThumbnailProvider = mkThumbnailProvider {
    format = "procreate";
    source = "LibrePaintProcreateThumbnail";
    buildTools = [ buildPkgs.zlib ];
    libraries = [ (pkgs.zlib.override { shared = false; }) ];
    test = ''
      $CXX_FOR_BUILD -std=c++17 -O2 -Wall -Werror -I. StoredThumbnailArchiveTest.cpp -lz -o test-run/archive-test
      (cd test-run && python3 ../make_test_archives.py && ./archive-test)
    '';
    flags = "-l:libz.a";
  };
  clipThumbnailProvider =
    let
      sqlite = import ../sqlite-amalgamation.nix { pkgs = buildPkgs; };
      sqliteFlags = "-w -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_THREADSAFE=1";
      # The macOS extensions compile the same reader.
      reader = ../../libs/ui/utils/clipstoredpreview;
    in
    mkThumbnailProvider {
      format = "clip";
      source = "LibrePaintClipThumbnail";
      test = ''
        sanitize="-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined"
        $CC_FOR_BUILD $sanitize ${sqliteFlags} -c ${sqlite}/sqlite3.c -o test-run/sqlite3.o
        $CC_FOR_BUILD $sanitize -Wall -Werror -I${sqlite} -c ${reader}/clipstoredpreview.c \
          -o test-run/clipstoredpreview.o
        $CXX_FOR_BUILD -std=c++17 $sanitize -Wall -Werror -I${reader} ClipStoredPreviewTest.cpp \
          test-run/clipstoredpreview.o test-run/sqlite3.o -o test-run/clip-test
        test-run/clip-test ${../../plugins/impex/clip/tests/data/emptyimage.clip}
        $CC -O2 ${sqliteFlags} -c ${sqlite}/sqlite3.c -o sqlite3.o
        $CC -O2 -Wall -Werror -I${sqlite} -c ${reader}/clipstoredpreview.c -o clipstoredpreview.o
      '';
      flags = "-I${reader} clipstoredpreview.o sqlite3.o";
    };

  # NSIS installer of the packaged tree. makensis runs on the build host, so
  # the installer needs no Windows machine.
  librepaintInstaller =
    buildPkgs.runCommand "librepaint-windows-installer-${librepaintUnwrapped.version}"
      {
        nativeBuildInputs = [
          buildPkgs.coreutils
          buildPkgs.nsis
          buildPkgs.unzip
        ];
      }
      ''
        work="$NIX_BUILD_TOP/installer"
        mkdir -p "$work" "$out"
        cp -r ${../../packaging/windows/installer}/. "$work/"
        chmod -R u+w "$work"
        unzip -q -j ${shellExtensionArchive} \
          'krita-nsis/kritashellex32.dll' \
          'krita-nsis/kritashellex64.dll' \
          'krita-nsis/license.rtf' \
          -d "$work"
        cp ${librepaintUnwrapped}/installer/librepaint.ico ${librepaintUnwrapped}/installer/librepaintfile.ico "$work/"
        cp ${procreateThumbnailProvider}/librepaint-procreate-thumbnail64.dll "$work/"
        cp ${clipThumbnailProvider}/librepaint-clip-thumbnail64.dll "$work/"
        cd "$work"
        makensis \
          -DKRITA_INSTALLER_64 \
          -DKRITA_VERSION=${librepaintUnwrapped.version}.0 \
          -DKRITA_VERSION_DISPLAY=${librepaintUnwrapped.version} \
          -DKRITA_INSTALLER_OUTPUT_NAME="$out/LibrePaint-${librepaintUnwrapped.version}-x86_64-windows-setup.exe" \
          -DKRITA_PACKAGE_ROOT=${librepaint} \
          -V2 -INPUTCHARSET UTF8 \
          installer_krita.nsi
        test -s "$out/LibrePaint-${librepaintUnwrapped.version}-x86_64-windows-setup.exe"
      '';

  # Dependency-only output: forces the Qt, KDE and codec builds without the
  # application, so a failed or interrupted bundle build can resume after the
  # dependencies are in the store.  The G'MIC plugin compiles against the Krita
  # build, so it belongs to the package and not to this source-independent
  # aggregate.
  dependencyInputs = buildPkgs.runCommand "librepaint-windows-dependency-inputs" { } ''
    mkdir -p "$out/nix-support"
    printf '%s\n' ${lib.escapeShellArgs (map toString librepaintUnwrapped.windowsRuntimeDependencies)} \
      > "$out/nix-support/dependency-members"
  '';
  devShell = pkgs.mkShell {
    inputsFrom = [ incrementalEnv ];
    nativeBuildInputs = [
      buildPkgs.ccache
      buildPkgs.nixfmt
    ];
    shellHook = ''
      export LIBREPAINT_WINDOWS_INCREMENTAL_SHELL=1
      export LIBREPAINT_WINDOWS_CMAKE_FLAGS_FILE=${windowsCmakeFlagsFile}
      export LIBREPAINT_WINDOWS_CONFIG_ID=${windowsConfigIdentity}
      export LIBREPAINT_WINDOWS_BUILD_PREPARER=${librepaintUnwrapped.buildPreparer}
      export PYTHONPATH=${librepaintUnwrapped.PYTHONPATH}
      echo "LibrePaint Windows cross environment (x86_64-w64-mingw32)"
      echo "  build: build-incremental ${incrementalPlatform} build"
    '';
  };
in
{
  inherit
    clipThumbnailProvider
    dependencyInputs
    devShell
    incrementalEnv
    librepaint
    librepaintArchive
    librepaintGmic
    librepaintInstaller
    librepaintUnwrapped
    procreateThumbnailProvider
    ;
}
