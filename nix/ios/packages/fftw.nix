{
  fftw,
  mkIOSAutotoolsPackage,
  packageSpec,
}:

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
    sed -i 's|^#define FFTW_CC .*|#define FFTW_CC "clang (iPadOS arm64)"|' config.h
  '';

  # LibrePaint's FindFFTW3 reads fftw3.pc and the headers. The CMake package
  # of an Autotools build defines no imported target, because only the CMake
  # build writes the FFTW3LibraryDepends.cmake that it includes. The install
  # therefore takes the library, the pkg-config file and the headers, and
  # leaves out the CMake package, the wisdom tools and the manuals.
  installTargets = [
    [
      "install-libLTLIBRARIES"
      "install-pkgconfigDATA"
    ]
    [
      "-C"
      "api"
      "install"
    ]
  ];

  meta = {
    description = "Static double-precision FFTW cross-compiled for the LibrePaint iPadOS target";
    inherit (fftw.meta) license;
  };
}
