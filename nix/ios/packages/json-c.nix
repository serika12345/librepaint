{
  json_c,
  mkIOSCMakePackage,
  packageSpec,
}:

mkIOSCMakePackage {
  pname = "json-c-ios";
  inherit (packageSpec) version;
  src = json_c.src;

  cmakeFlags = packageSpec.cmake_args;

  requiredPaths = [
    "include/json-c/json.h"
    "lib/libjson-c.a"
    "lib/pkgconfig/json-c.pc"
  ];
  staticArchives = [ "lib/libjson-c.a" ];

  meta = {
    description = "Static json-c cross-compiled for the Krita iPadOS target";
    inherit (json_c.meta) license;
  };
}
