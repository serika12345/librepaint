{
  libffiReal,
  mkIOSAutotoolsPackage,
  packageSpec,
}:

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
