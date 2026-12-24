{
  lib,
  libdeflate,
  mkIOSCMakePackage,
  packageSpec,
}:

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

  meta = {
    description = "Static libdeflate cross-compiled for the Krita iPadOS target";
    inherit (libdeflate.meta) license;
  };
}
