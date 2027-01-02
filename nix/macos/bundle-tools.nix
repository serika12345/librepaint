# The programs that assemble LibrePaint.app around an installed application.
#
# The package and the incremental build run the same programs, so a runtime
# file, a link or a launcher variable added here reaches both.  Nothing in this
# file depends on the LibrePaint sources: the development shell carries the
# programs without a compilation.
{
  pkgs,
  buildInputs,
  frameworks,
  ffmpeg,
  gmicPlugin,
  mlt,
  pythonRuntime,
  pythonSearchPath,
}:

let
  inherit (pkgs) lib;
  qt = pkgs.qt6Packages;
  qtTranslations = import ../qt-translations.nix { buildPkgs = pkgs; };
  runtimeQtPlugins = [
    qt.qtimageformats
    frameworks.kimageformats
  ];

  # Enter the standard build environment with the given inputs.  A Nix build and
  # a user's shell both start from an empty environment.
  stdenvProgram =
    name:
    {
      nativeBuildInputs,
      buildInputs,
      variables ? "",
      script,
    }:
    let
      body = pkgs.writeText "${name}-body" ''
        export stdenv=${pkgs.stdenv}
        export strictDeps=1
        # Both programs write their last argument.
        export out="$3" prefix="$3"
        export nativeBuildInputs="${toString (map lib.getDev nativeBuildInputs)}"
        export buildInputs="${toString (map lib.getDev buildInputs)}"
        ${variables}
        source "$stdenv/setup"
        set +u
        # Like nix develop: the compiler accepts paths of the work tree.
        export NIX_ENFORCE_PURITY=0
        set -eo pipefail
        ${script}
      '';
    in
    pkgs.writeShellScriptBin name ''
      set -euo pipefail
      work="$(${pkgs.coreutils}/bin/mktemp -d)"
      trap '${pkgs.coreutils}/bin/rm -rf -- "$work"' EXIT
      ${pkgs.coreutils}/bin/env -i \
          HOME="$work" TMPDIR="$work" NIX_BUILD_TOP="$work" \
          NIX_BUILD_CORES="$(${pkgs.coreutils}/bin/nproc)" \
          PATH=/path-not-set NIX_STORE=/nix/store \
          ${pkgs.stdenv.shell} ${body} "$@"
    '';

  # A build of the G'MIC plugin with the recipe of the package, for an
  # application outside the Nix store.  The build directory persists.
  # Arguments: <application prefix> <build directory> <new output prefix>
  buildGmic = stdenvProgram "librepaint-macos-build-gmic" {
    inherit (gmicPlugin) nativeBuildInputs;
    # The recipe takes the application as one of its inputs; the argument
    # replaces it.
    buildInputs = lib.filter (
      input: !(lib.hasPrefix "librepaint-" (lib.getName input))
    ) gmicPlugin.buildInputs;
    variables = ''
      export cmakeFlags="${toString gmicPlugin.cmakeFlags}"
      export dontWrapQtApps=1
      export enableParallelBuilding=1
    '';
    script = ''
      application="$1"
      build="$2"
      source="$build/$(basename ${gmicPlugin.src})"
      if [[ ! -f "$source/.librepaint-prepared" ]]; then
          mkdir -p "$source"
          cp -R ${gmicPlugin.src}/. "$source/"
          chmod -R u+w "$source"
          cd "$source/gmic-qt"
          ${gmicPlugin.postPatch}
          touch "$source/.librepaint-prepared"
      fi
      export CMAKE_PREFIX_PATH="$application:''${CMAKE_PREFIX_PATH-}"
      cd "$source/gmic-qt"
      cmakeConfigurePhase
      make -j"$NIX_BUILD_CORES"
      make install
    '';
  };

  # The launcher embeds the path of the output, so the bundle is a copy of the
  # application and not a link farm, and it runs from that path only.
  # Arguments: <application prefix> <G'MIC prefix> <new output prefix>
  assembleApp = stdenvProgram "librepaint-macos-assemble-app" {
    nativeBuildInputs = [ qt.wrapQtAppsHook ];
    # The image format plugins beyond qtbase that upstream Krita's bundle
    # carries, through which QImageReader reads patterns and reference images.
    buildInputs = buildInputs ++ runtimeQtPlugins;
    variables = ''
      export qtWrapperArgs="--set FONTCONFIG_FILE ${pkgs.fontconfig.out}/etc/fonts/fonts.conf --prefix PYTHONPATH : ${pythonSearchPath}"
    '';
    script = ''
      application="$1"
      gmic="$2"
      cp -a "$application" "$out"
      chmod -R u+w "$out"
      cp -a "$gmic/." "$out/"
      chmod -R u+w "$out"

      # The libraries that the application links carry translation catalogs,
      # which the application looks up next to its own below share/locale, as
      # in upstream Krita's bundle, whose dependencies share one prefix. Qt
      # keeps its catalogs in a package of their own. buildInputs holds the dev
      # outputs of the libraries, and the catalogs are in their out outputs.
      mkdir -p "$out/share/locale"
      for input in ${
        toString (
          map (input: input.out or input) (buildInputs ++ runtimeQtPlugins ++ [ frameworks.karchive ])
        )
      }; do
          if [[ -d "$input/share/locale" ]]; then
              cp -RLn "$input/share/locale/." "$out/share/locale/"
              # The copied directories keep the read-only mode of the store,
              # and the next library adds its catalogs to the same languages.
              chmod -R u+w "$out/share/locale"
          fi
      done
      cp -RL ${qtTranslations}/translations "$out/translations"
      chmod -R u+w "$out/translations"

      app="$out/bin/LibrePaint.app"
      mkdir -p "$out/lib"
      ln -s ${pythonRuntime} "$out/lib/Python.framework"
      mkdir -p "$app/Contents/PlugIns"
      ln -s ${mlt}/lib/mlt "$app/Contents/PlugIns/mlt"
      ln -s ${mlt}/share/mlt "$app/Contents/Resources/mlt"
      ln -s ${lib.getExe ffmpeg} "$app/Contents/MacOS/ffmpeg"
      ln -s ${lib.getExe' ffmpeg "ffprobe"} "$app/Contents/MacOS/ffprobe"

      # wrapQtAppsHook runs in the fixup phase, which this program skips.
      outputBin=out
      qtOwnPathsHook
      wrapQtApp "$app/Contents/MacOS/LibrePaint"
      # The script runner stays outside the bundle, so name its prefix.
      wrapQtApp "$out/bin/kritarunner" --set KIS_TEST_PREFIX_PATH "$out"
    '';
  };
in
pkgs.symlinkJoin {
  name = "librepaint-macos-bundle-tools";
  paths = [
    assembleApp
    buildGmic
  ];
}
