{
  expat,
  lib,
  mkIOSCMakePackage,
  packageSpec,
  toolchain,
}:

assert lib.assertMsg (
  packageSpec.dependencies == [ ]
) "Expat iOS manifest must not have target dependencies";

mkIOSCMakePackage {
  pname = "expat-ios";
  inherit (packageSpec) version;
  src = expat.src;

  cmakeFlags = packageSpec.cmake_args;

  requiredPaths = [
    "include/expat.h"
    "include/expat_config.h"
    "include/expat_external.h"
    "lib/libexpat.a"
    "lib/pkgconfig/expat.pc"
  ];

  staticArchives = [ "lib/libexpat.a" ];

  postInstallCheck = ''
    if test -e "$out/bin/xmlwf"; then
      echo "error: the target-only Expat output contains the xmlwf executable" >&2
      exit 1
    fi
    if find "$out/lib" -maxdepth 1 -name 'libexpat*.dylib' -print -quit | grep -q .; then
      echo "error: the static-only Expat output contains a dynamic library" >&2
      exit 1
    fi
  '';

  meta = {
    description = "Static Expat cross-compiled for the pinned Krita iPadOS target";
    license = lib.licenses.mit;
  };
}
