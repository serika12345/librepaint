{
  mkIOSCMakePackage,
  openjpeg,
  packageSpec,
}:

mkIOSCMakePackage {
  pname = "openjpeg-ios";
  inherit (packageSpec) version;
  src = openjpeg.src;

  cmakeFlags = packageSpec.cmake_args;

  requiredPaths = [
    "include/openjpeg-2.5/openjpeg.h"
    "lib/libopenjp2.a"
  ];
  staticArchives = [ "lib/libopenjp2.a" ];

  meta = {
    description = "Static OpenJPEG cross-compiled for the Krita iPadOS target";
    inherit (openjpeg.meta) license;
  };
}
