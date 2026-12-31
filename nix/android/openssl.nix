# OpenSSL for Android, linked statically into Qt Network and into the ssl and
# hashlib modules of Python.
{
  android,
  pkgs,
}:

pkgs.stdenv.mkDerivation {
  pname = "openssl-android-${android.abi}";
  inherit (pkgs.openssl) version src;
  strictDeps = true;
  dontPatchELF = true;
  dontStrip = true;
  nativeBuildInputs = [ pkgs.perl ];
  configurePhase = ''
    runHook preConfigure
    export ANDROID_NDK_ROOT=${android.ndkRoot}
    export PATH="${android.toolBin}:$PATH"
    perl ./Configure android-${if android.cpu == "aarch64" then "arm64" else android.cpu} \
      -D__ANDROID_API__=${android.apiLevel} -fPIC \
      no-shared no-apps no-docs no-tests \
      --prefix="$out" --libdir=lib
    runHook postConfigure
  '';
  buildPhase = ''
    runHook preBuild
    make -j"$NIX_BUILD_CORES" build_libs
    runHook postBuild
  '';
  installPhase = ''
    runHook preInstall
    make install_dev
    runHook postInstall
  '';
  meta = { inherit (pkgs.openssl.meta) license; };
}
