{
  autoreconfHook,
  gsl,
  mkIOSAutotoolsPackage,
  packageSpec,
}:

mkIOSAutotoolsPackage {
  pname = "gsl-ios";
  inherit (packageSpec) version;
  src = gsl.src;

  # The application links the two static archives. The patch keeps the
  # command-line programs, gsl-config, the Autoconf macro and the manuals
  # out of the install, so Automake regenerates the build files.
  patches = [ ../patches/gsl-library-only-install.patch ];
  nativeBuildInputs = [ autoreconfHook ];

  configureFlags = packageSpec.configure_args;

  requiredPaths = [
    "include/gsl/gsl_math.h"
    "include/gsl/gsl_multimin.h"
    "lib/libgsl.a"
    "lib/libgslcblas.a"
    "lib/pkgconfig/gsl.pc"
  ];
  staticArchives = [
    "lib/libgsl.a"
    "lib/libgslcblas.a"
  ];

  meta = {
    description = "Static GNU Scientific Library cross-compiled for the LibrePaint iPadOS target";
    inherit (gsl.meta) license;
  };
}
