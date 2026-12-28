# packaging/windows/thumbnails/CMakeLists.txt: the thumbnail DLLs for Windows,
# or the tests of their readers for a host that can run them.
{
  cmake,
  lib,
  python3,
  sqliteAmalgamation,
  stdenv,
  zlib,
}:

stdenv.mkDerivation {
  name = "librepaint-thumbnails";
  src = lib.fileset.toSource {
    root = ../..;
    fileset = lib.fileset.unions [
      ../../libs/ui/utils/clipstoredpreview
      ../../packaging/windows/thumbnails
      ../../plugins/impex/clip/tests/data/emptyimage.clip
    ];
  };
  sourceRoot = "source/packaging/windows/thumbnails";

  strictDeps = true;
  nativeBuildInputs = [
    cmake
    python3
  ];
  buildInputs = [ zlib ];
  cmakeFlags = [ "-DSQLITE_AMALGAMATION_DIR:PATH=${sqliteAmalgamation}" ];

  doCheck = true;

  # The build of the tests installs nothing.
  installPhase = ''
    runHook preInstall
    mkdir -p "$out"
    cmake --install .
    runHook postInstall
  '';
}
