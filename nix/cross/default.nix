# CMake, Meson and Autotools builders for a target whose compiler does not come
# from nixpkgs. `platform` holds the values that differ between the targets;
# nix/android/cross.nix and nix/ios/cross.nix define them. Every other argument
# of a package is an argument of mkDerivation, so the phases, hooks and flag
# lists have their nixpkgs names.
{ pkgs, platform }:

let
  inherit (pkgs) lib;

  exports =
    variables:
    lib.concatLines (lib.mapAttrsToList (name: value: ''export ${name}="${value}"'') variables);

  # Static libraries stay in the output closure of their consumers, so every
  # package sees the dependencies of its dependencies as well.
  closure = args: map toString (lib.closePropagation (args.dependencies or [ ]));

  # Configure scripts and Meson read the target compiler from the environment.
  # They replace the build machine's compiler that the setup hooks export.
  targetEnvironment =
    args:
    exports (
      platform.tools
      // {
        CFLAGS = platform.compileFlags;
        CXXFLAGS = platform.compileFlags;
        CPPFLAGS = toString (map (path: "-I${path}/include") (closure args));
        LDFLAGS = toString ([ platform.linkFlags ] ++ map (path: "-L${path}/lib") (closure args));
      }
    );

  # nixpkgs' pkg-config hook limits the search path to the declared
  # dependencies.
  mkPackage =
    {
      tools ? [ ],
      environment,
    }:
    attributes: args:
    platform.stdenv.mkDerivation (
      platform.attributes
      // {
        strictDeps = true;
        dontStrip = true;
        enableParallelBuilding = true;
        propagatedBuildInputs = args.dependencies or [ ];
      }
      // attributes
      // removeAttrs args [ "dependencies" ]
      // {
        nativeBuildInputs =
          tools ++ [ pkgs.pkg-config ] ++ platform.nativeBuildInputs ++ args.nativeBuildInputs or [ ];
        preConfigure = environment + args.preConfigure or "";
      }
    );
in
{
  inherit platform;

  # `name` built with `build` from the source and the version of `source`.
  # `extra` maps names to the arguments that one platform adds: lists are
  # appended, other values are set.
  recipe =
    extra: build: name: source: args:
    let
      common = {
        pname = "${name}-${platform.suffix}";
        inherit (source) version src;
        meta = { inherit (source.meta) license; };
      }
      // args;
    in
    build (
      common
      // lib.mapAttrs (
        attribute: value: if lib.isList value then common.${attribute} or [ ] ++ value else value
      ) (extra.${name} or { })
    );

  # Some sources hold a Bazel file named BUILD, with which a directory named
  # build collides on a file system that ignores case.
  mkCMakePackage =
    args:
    mkPackage
      {
        tools = [
          pkgs.cmake
          pkgs.ninja
        ];
        environment = exports platform.cmakeEnvironment;
      }
      {
        configurePhase = ''
          runHook preConfigure
          cmake -S . -B _build $cmakeFlags -DCMAKE_INSTALL_PREFIX="$out"
          cd _build
          runHook postConfigure
        '';
      }
      (
        args
        // {
          cmakeFlags = [
            "-GNinja"
            "-DCMAKE_BUILD_TYPE=Release"
            "-DCMAKE_POSITION_INDEPENDENT_CODE=ON"
            "-DCMAKE_PREFIX_PATH=${lib.concatStringsSep ";" (closure args)}"
            "-DCMAKE_FIND_ROOT_PATH=${lib.concatStringsSep ";" (closure args)}"
            "-DBUILD_TESTING=OFF"
          ]
          ++ platform.cmakeFlags
          ++ args.cmakeFlags or [ ];
        }
      );

  mkMesonPackage =
    args:
    mkPackage
      {
        tools = [
          pkgs.meson
          pkgs.ninja
          pkgs.python3
        ];
        environment = targetEnvironment args;
      }
      {
        configurePhase = ''
          runHook preConfigure
          patchShebangs .
          meson setup build --cross-file ${pkgs.writeText "meson-cross.conf" platform.mesonCrossFile} \
            --prefix "$out" --buildtype release --default-library static $mesonFlags
          cd build
          runHook postConfigure
        '';
        installPhase = "mesonInstallPhase";
      }
      args;

  mkAutotoolsPackage =
    args:
    mkPackage
      {
        # Autoconf optimises by default only while CFLAGS is unset.
        environment = targetEnvironment args + ''
          export CFLAGS="-O2 $CFLAGS" CXXFLAGS="-O2 $CXXFLAGS"
        '';
      }
      { }
      (
        args
        // {
          configureFlags = [
            "--build=${pkgs.stdenv.buildPlatform.config}"
            "--host=${platform.host}"
            "--enable-static"
            "--disable-shared"
          ]
          ++ args.configureFlags or [ ];
          # Libtool installs a .la file next to every library and has no option
          # to skip it. Consumers link through pkg-config and CMake package
          # files.
          postInstall = ''
            find "$out" -name '*.la' -delete
          ''
          + args.postInstall or "";
        }
      );
}
