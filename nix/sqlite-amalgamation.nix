# SQLite as the two files sqlite3.c and sqlite3.h, generated from the source
# of the nixpkgs package. Targets that nixpkgs does not build for compile them
# with their own toolchain.
{ pkgs }:

pkgs.stdenv.mkDerivation {
  pname = "sqlite-amalgamation";
  inherit (pkgs.sqlite) version src;

  nativeBuildInputs = [ pkgs.unzip ];
  configurePhase = ''
    runHook preConfigure
    ./configure --disable-tcl
    runHook postConfigure
  '';
  buildFlags = [ "sqlite3.c" ];
  installPhase = ''
    runHook preInstall
    install -Dm644 -t "$out" sqlite3.c sqlite3.h
    runHook postInstall
  '';

  meta = {
    description = "SQLite amalgamation";
    inherit (pkgs.sqlite.meta) license;
  };
}
