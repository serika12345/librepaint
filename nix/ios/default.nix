# The iPadOS packages: the static dependencies, the application and its IPA.
{
  pkgs,
  versionsFile,
  kritaSource,
  desktopKrita,
  desktopKImageFormats,
}:

let
  inherit (pkgs) lib;

  # The NAME=value lines of versions.env, which check-host.sh sources.
  versions = lib.listToAttrs (
    map (match: lib.nameValuePair (lib.elemAt match 0) (lib.elemAt match 1)) (
      lib.filter (match: match != null) (
        map (builtins.match "([A-Z_]+)=(.*)") (lib.splitString "\n" (lib.readFile versionsFile))
      )
    )
  );

  toolchain = import ./toolchain.nix { inherit versions; };
  kfHostTooling = import ./kf-host-tooling.nix { inherit pkgs; };
  qt-xcrun-shim = import ./qt-xcrun-shim.nix { inherit pkgs toolchain; };
  cross = import ./cross.nix {
    inherit pkgs toolchain;
    xcrun = qt-xcrun-shim;
  };

  dependencies = lib.mapAttrs' (name: lib.nameValuePair "${name}-ios") (
    import ./dependencies.nix {
      inherit cross pkgs;
      inherit (kfHostTooling) kf6HostTooling;
    }
  );

  python = import ./python.nix {
    inherit cross pkgs toolchain;
    expat = dependencies.expat-ios;
    libffi = dependencies.libffi-ios;
    qtbase = dependencies.qtbase-ios;
    zlib = dependencies.zlib-ios;
  };

  krita-ios-app = lib.callPackageWith (pkgs // dependencies) ./krita.nix {
    inherit
      cross
      kfHostTooling
      kritaSource
      python
      ;
    gmicQtSource = import ../cross/gmic-qt-source.nix { inherit pkgs; };
    qtXcrunShim = qt-xcrun-shim;
  };

  # Hooks of the application can retain its source path through their string
  # contexts even when the phases never run.
  incrementalDiscardedHooks = [
    "preUnpack"
    "postUnpack"
    "prePatch"
    "postPatch"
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

  # The native tools, target closure and CMake flags of the application
  # without its source. A recorded `nix develop --profile` of this derivation
  # is the stable environment of the repository-local incremental Ninja tree.
  krita-ios-incremental-env = krita-ios-app.overrideAttrs (
    old:
    {
      pname = "krita-ios-incremental-env";
      version = "1";
      src = null;
      patches = [ ];
      nativeBuildInputs = old.nativeBuildInputs ++ [ pkgs.ccache ];
      # The incremental tree builds the default development channel.
      cmakeFlags = lib.remove "-DLIBREPAINT_CHANNEL:STRING=release" old.cmakeFlags;
      dontUnpack = true;
      phases = [ "installPhase" ];
      installPhase = ''
        mkdir -p "$out"
      '';
      doInstallCheck = false;
    }
    // lib.genAttrs incrementalDiscardedHooks (_hook: "")
  );

  krita-ios-ipa = pkgs.callPackage ./ipa.nix {
    inherit desktopKImageFormats desktopKrita krita-ios-app;
    inherit (dependencies)
      qtbase-ios
      qtdeclarative-ios
      kimageformats-ios
      qtimageformats-ios
      qtsvg-ios
      ;
  };

  ios-dependencies =
    let
      paths = lib.attrValues dependencies;
    in
    pkgs.symlinkJoin {
      name = "krita-ios-dependencies-bootstrap";
      inherit paths;
      postBuild = ''
        rm -f "$out/nix-support/propagated-build-inputs"
        echo ${toString paths} > "$out/nix-support/propagated-build-inputs"
      '';
    };
in
dependencies
// {
  host-kconfig-compiler = kfHostTooling.kconfigCompiler;
  kf6-host-tooling = kfHostTooling.kf6HostTooling;
  inherit
    ios-dependencies
    krita-ios-app
    krita-ios-incremental-env
    krita-ios-ipa
    python
    qt-xcrun-shim
    ;
}
