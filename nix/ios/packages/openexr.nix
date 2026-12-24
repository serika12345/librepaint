{
  imath-ios,
  libdeflate-ios,
  mkIOSCMakePackage,
  openexr,
  packageSpec,
}:

mkIOSCMakePackage {
  pname = "openexr-ios";
  inherit (packageSpec) version;
  src = openexr.src;

  targetDependencies = [
    imath-ios
    libdeflate-ios
  ];
  cmakeFlags = packageSpec.cmake_args;

  requiredPaths = [
    "include/OpenEXR/ImfRgbaFile.h"
    "lib/libOpenEXR-3_5.a"
    "lib/cmake/OpenEXR/OpenEXRConfig.cmake"
  ];
  staticArchives = [ "lib/libOpenEXR-3_5.a" ];

  meta = {
    description = "Static OpenEXR cross-compiled for the Krita iPadOS target";
    inherit (openexr.meta) license;
  };
}
