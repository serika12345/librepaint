{
  lib,
  libdeflate,
  mkIOSCMakePackage,
  packageSpec,
}:

assert lib.assertMsg (libdeflate.version == packageSpec.version)
  "libdeflate source version ${libdeflate.version} does not match iOS manifest ${packageSpec.version}";
assert lib.assertMsg (
  packageSpec.dependencies == [ ]
) "libdeflate iOS manifest unexpectedly gained target dependencies";

mkIOSCMakePackage {
  pname = "libdeflate-ios";
  inherit (packageSpec) version;
  src = libdeflate.src;

  cmakeFlags = packageSpec.cmake_args;

  requiredPaths = [
    "include/libdeflate.h"
    "lib/libdeflate.a"
    "lib/cmake/libdeflate/libdeflate-config.cmake"
    "lib/cmake/libdeflate/libdeflate-targets.cmake"
  ];
  staticArchives = [ "lib/libdeflate.a" ];

  # The libtiff and OpenEXR package configurations load this package and link
  # its static target.
  postInstallCheck = ''
    grep -Fq 'add_library(libdeflate::libdeflate_static STATIC IMPORTED)' \
      "$out/lib/cmake/libdeflate/libdeflate-targets.cmake"
  '';

  meta = {
    description = "Static libdeflate cross-compiled for the Krita iPadOS target";
    inherit (libdeflate.meta) license;
  };
}
