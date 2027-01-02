{
  pkgs,
  source,
}:

let
  inherit (pkgs) lib;
  frameworks = import ./kde-frameworks.nix { inherit pkgs; };
  kseexpr =
    (pkgs.kseexpr.override {
      kdePackages = pkgs.kdePackages // {
        inherit (frameworks) ki18n;
      };
    }).overrideAttrs
      (old: {
        # Apple silicon renders cellnoise, voronoi, hash and pick differently
        # from x86_64 without this fix inside KSeExpr, see
        # nix/cross/dependencies.nix.  Remove it with the mobile copy.
        patches = (old.patches or [ ]) ++ [ ../patches/kseexpr-negative-integer-conversion.patch ];
      });
  python = import ../pyqt6.nix {
    inherit lib;
    python = pkgs.python3;
  };
  pythonPackages = python.pkgs;
  pythonVersion = python.pythonVersion;
  runtimePyQt = pythonPackages.pyqt6;
  runtimePython = python.withPackages (packages: [
    runtimePyQt
    packages."pyqt6-sip"
  ]);
  # The standalone framework changes only when Python or PyQt changes; source
  # edits rebuild the application without rebuilding this runtime input.
  pythonRuntime =
    pkgs.runCommand "librepaint-python-framework-${pythonVersion}"
      {
        nativeBuildInputs = [ pkgs.darwin.cctools ];
        passthru = {
          inherit runtimePyQt;
        };
      }
      ''
        versionDir="$out/Versions/${pythonVersion}"
        pythonLib="$versionDir/Python"
        pythonStdlib="$versionDir/lib/python${pythonVersion}"

        mkdir -p "$pythonStdlib/site-packages" "$versionDir/Resources"
        cp ${python}/lib/libpython${pythonVersion}.dylib "$pythonLib"
        chmod u+w "$pythonLib"
        install_name_tool \
          -id "@rpath/Python.framework/Versions/${pythonVersion}/Python" \
          "$pythonLib"

        cp -RL ${python}/lib/python${pythonVersion}/. "$pythonStdlib"
        chmod -R u+w "$pythonStdlib"
        rm -rf "$pythonStdlib/site-packages"
        mkdir -p "$pythonStdlib/site-packages"
        cp -RL ${runtimePython}/${python.sitePackages}/. \
          "$pythonStdlib/site-packages"

        mkdir -p "$versionDir/lib"
        ln -s ../Python "$versionDir/lib/libpython${pythonVersion}.dylib"
        ln -s "${pythonVersion}" "$out/Versions/Current"
        ln -s Versions/Current/Python "$out/Python"
        ln -s Versions/Current/Resources "$out/Resources"
      '';
  krita = import ./krita.nix {
    inherit
      pkgs
      source
      frameworks
      kseexpr
      pythonPackages
      pythonRuntime
      ;
  };
  inherit (krita)
    bundleTools
    librepaint
    librepaintUnwrapped
    ;
  # The standalone application bundle for distribution. The Developer ID
  # signature needs the publisher's keys, so the bundle leaves Nix unsigned
  # and packaging/macos/macos-deploy.py --sign-app signs a copy.
  deploySource = lib.fileset.toSource {
    root = ../..;
    fileset = lib.fileset.unions [
      ../../krita/integration/common/appex_sandbox.entitlements
      ../../packaging/macos/fonts.conf
      ../../packaging/macos/macos-bundle-launcher.c
      ../../packaging/macos/macos-deploy.py
      ../../packaging/macos/qt.conf
      ../../scripts/platform/audit-macos-bundle.py
    ];
  };
  # Editing the check or its exclusions rebuilds the bundle and not Krita.
  packageContentsCheck = lib.fileset.toSource {
    root = ../..;
    fileset = import ../package-contents-check.nix { inherit lib; } "macos";
  };
  qt = pkgs.qt6Packages;
  librepaintStandalone =
    pkgs.runCommandCC "librepaint-macos-standalone"
      {
        # The interpreter of the bundled framework compiles its modules.
        nativeBuildInputs = [
          pkgs.darwin.cctools
          pkgs.rsync
          python
        ];
        closure = pkgs.closureInfo { rootPaths = [ librepaint ]; };
      }
      ''
        python3 ${deploySource}/packaging/macos/macos-deploy.py \
          --install-dir ${librepaint} \
          --closure-file "$closure/store-paths" \
          --output-dir "$out" \
          --source ${deploySource} \
          --unsigned
        python3 ${packageContentsCheck}/scripts/platform/check-package-contents.py package \
          --platform macos \
          --package "$out/LibrePaint.app" \
          --exclusions ${packageContentsCheck}/packaging/macos/package-exclusions.json \
          --install-prefix ${librepaint} \
          ${
            lib.concatMapStringsSep " " (module: "--qt-plugins ${module}/lib/qt-6/plugins") [
              qt.qtbase
              qt.qtdeclarative
              qt.qtimageformats
              qt.qtsvg
            ]
          } \
          --qmlimportscanner ${qt.qtdeclarative}/libexec/qmlimportscanner \
          --qml-import-path ${librepaint}/lib/qt-6/qml \
          --qml-import-path ${qt.qtdeclarative}/lib/qt-6/qml \
          --qml-import-path ${qt.qt5compat}/lib/qt-6/qml
      '';
  macosDependencyMembers = librepaintUnwrapped.macosDependencyMembers;
  # Keep a source-independent reference to every direct input used by the
  # macOS app recipe. The manifest makes the members part of this output's
  # runtime closure without trying to merge their overlapping directory trees.
  macosDependencies =
    pkgs.runCommand "librepaint-macos-dependencies"
      {
        passthru.macosDependencyMembers = macosDependencyMembers;
      }
      ''
        mkdir -p "$out/nix-support"
        printf '%s\n' ${lib.escapeShellArgs (map toString macosDependencyMembers)} \
          > "$out/nix-support/macos-dependency-members"
      '';
  devShell = pkgs.mkShell {
    inputsFrom = [ librepaintUnwrapped ];
    packages = [ pkgs.nixfmt ];

    shellHook = ''
      echo "LibrePaint macOS development shell"
      echo "  build: nix build .#librepaint-macos"
    '';
  };
in
{
  inherit
    bundleTools
    devShell
    frameworks
    librepaint
    librepaintStandalone
    librepaintUnwrapped
    macosDependencies
    ;
}
