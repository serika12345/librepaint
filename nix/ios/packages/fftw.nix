{
  fftw,
  lib,
  mkIOSAutotoolsPackage,
  packageSpec,
  toolchain,
}:

assert lib.assertMsg (
  fftw.version == packageSpec.version
) "FFTW source version ${fftw.version} does not match iOS manifest ${packageSpec.version}";
assert lib.assertMsg (
  packageSpec.build_system == "autotools"
) "FFTW iOS manifest build system must be Autotools";
assert lib.assertMsg (
  packageSpec.dependencies == [ ]
) "FFTW iOS manifest unexpectedly gained target dependencies";

mkIOSAutotoolsPackage {
  pname = "fftw-ios";
  inherit (packageSpec) version;
  src = fftw.src;

  configureFlags = packageSpec.configure_args;

  requiredPaths = [
    "include/fftw3.h"
    "lib/libfftw3.a"
    "lib/pkgconfig/fftw3.pc"
  ];
  staticArchives = [ "lib/libfftw3.a" ];

  # FFTW records the compiler command line in the library. The command line
  # names the external Xcode installation, so a fixed description replaces it.
  postConfigure = ''
    grep -q '^#define FFTW_CC ' config.h
    sed -i 's|^#define FFTW_CC .*|#define FFTW_CC "clang (iPadOS arm64)"|' config.h
  '';

  # LibrePaint's FindFFTW3 reads fftw3.pc. The CMake package files of an
  # Autotools install refer to a FFTW3LibraryDepends.cmake that this install
  # does not write, so they are removed together with the wisdom tool, the
  # manuals and the libtool archive.
  postInstall = ''
    rm -rf "$out/bin" "$out/share" "$out/lib/cmake"
    rm -f "$out/lib/libfftw3.la"
  '';

  postInstallCheck = ''
    if test -e "$out/lib/cmake"; then
      echo "error: FFTW output retains CMake package files" >&2
      exit 1
    fi
    exported_symbols="$(${toolchain.toolchainDir}/nm -gU "$out/lib/libfftw3.a")"
    for symbol in \
      _fftw_execute \
      _fftw_plan_dft_r2c_2d \
      _fftw_plan_dft_c2r_2d; do
      if ! grep -Eq "[[:space:]]T[[:space:]]+$symbol$" <<<"$exported_symbols"; then
        echo "error: libfftw3.a omits public symbol $symbol" >&2
        exit 1
      fi
    done
  '';

  meta = {
    description = "Static double-precision FFTW cross-compiled for the LibrePaint iPadOS target";
    inherit (fftw.meta) license;
  };
}
