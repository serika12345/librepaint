{
  lib,
  libpng,
  mkIOSCMakePackage,
  packageSpec,
  toolchain,
  zlib-ios,
}:

assert lib.assertMsg (
  packageSpec.dependencies == [ "zlib" ]
) "libpng iOS manifest target dependencies must be exactly [ zlib ]";

mkIOSCMakePackage {
  pname = "libpng-ios";
  inherit (packageSpec) version;
  src = libpng.src;

  targetDependencies = [ zlib-ios ];

  cmakeFlags = packageSpec.cmake_args;

  requiredPaths = [
    "include/png.h"
    "include/pngconf.h"
    "include/pnglibconf.h"
    "lib/libpng.a"
    "lib/libpng16.a"
    "lib/libpng/libpng16.cmake"
    "lib/cmake/PNG/PNGConfig.cmake"
    "lib/cmake/PNG/PNGTargets.cmake"
    "lib/pkgconfig/libpng.pc"
    "lib/pkgconfig/libpng16.pc"
    "nix-support/propagated-build-inputs"
  ];

  # libpng.a is a relative compatibility symlink; inspect its real archive.
  staticArchives = [ "lib/libpng16.a" ];

  meta = {
    description = "Static libpng cross-compiled for the pinned Krita iPadOS target";
    license = lib.licenses.libpng2;
  };
}
