{
  lib,
  lcms2,
  mkIOSCMakePackage,
  packageSpec,
  toolchain,
}:

assert lib.assertMsg (
  packageSpec.dependencies == [ ]
) "Little CMS iOS manifest unexpectedly gained target dependencies";

mkIOSCMakePackage {
  pname = "lcms2-ios";
  inherit (packageSpec) version;
  src = lcms2.src;

  patches = [
    ../patches/lcms2-no-libm-on-apple.patch
    ../patches/lcms2-config-find-threads.patch
  ];

  cmakeFlags = packageSpec.cmake_args;

  requiredPaths = [
    "include/lcms2.h"
    "include/lcms2_plugin.h"
    "lib/liblcms2.a"
    "lib/cmake/lcms2/lcms2-config.cmake"
    "lib/cmake/lcms2/lcms2-config-version.cmake"
    "lib/cmake/lcms2/lcms2-targets.cmake"
    "lib/cmake/lcms2/lcms2-targets-release.cmake"
    "lib/pkgconfig/lcms2.pc"
  ];

  staticArchives = [ "lib/liblcms2.a" ];

  postInstallCheck = ''
    config="$out/lib/cmake/lcms2/lcms2-config.cmake"
    grep -Fxq 'find_dependency(Threads)' "$config"
  '';

  meta = {
    description = "Static Little CMS cross-compiled for the pinned Krita iPadOS target";
    inherit (lcms2.meta) license;
  };
}
