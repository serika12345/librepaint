{
  lib,
  libffiReal,
  mkIOSAutotoolsPackage,
  packageSpec,
  toolchain,
}:

assert lib.assertMsg (
  packageSpec.build_system == "autotools"
) "libffi iOS manifest build system must be Autotools";
assert lib.assertMsg (
  packageSpec.dependencies == [ ]
) "libffi iOS manifest unexpectedly gained target dependencies";
assert lib.assertMsg (
  packageSpec.configure_args == [ "--with-gcc-arch=generic" ]
) "libffi iOS configure feature contract changed";

mkIOSAutotoolsPackage {
  pname = "libffi-ios";
  inherit (packageSpec) version;
  src = libffiReal.src;

  configureFlags = packageSpec.configure_args;

  requiredPaths = [
    "include/ffi.h"
    "lib/libffi.a"
    "lib/pkgconfig/libffi.pc"
  ];
  staticArchives = [ "lib/libffi.a" ];

  postInstall = ''
    rm -f "$out/lib/libffi.la"
  '';

  meta = {
    description = "Static libffi cross-compiled for the Krita iPadOS target";
    inherit (libffiReal.meta) license;
  };
}
