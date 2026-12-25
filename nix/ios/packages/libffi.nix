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
  # --disable-docs leaves the Texinfo manual out of the build. The man pages
  # have no configure option, so the install targets take the library,
  # libffi.pc and the headers. --disable-builddir keeps the build in the
  # source tree instead of a subdirectory named after the host, so the
  # install target of the include directory is found there.
  installTargets = packageSpec.make_install_targets;

  requiredPaths = [
    "include/ffi.h"
    "lib/libffi.a"
    "lib/pkgconfig/libffi.pc"
  ];
  staticArchives = [ "lib/libffi.a" ];

  meta = {
    description = "Static libffi cross-compiled for the Krita iPadOS target";
    inherit (libffiReal.meta) license;
  };
}
