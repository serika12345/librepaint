{
  gsl,
  mkIOSAutotoolsPackage,
  packageSpec,
}:

mkIOSAutotoolsPackage {
  pname = "gsl-ios";
  inherit (packageSpec) version;
  src = gsl.src;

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

  # The application links the two static archives. The command-line programs,
  # gsl-config, the manuals and the libtool archives stay out of the output.
  postInstall = ''
    rm -rf "$out/bin" "$out/share"
    rm -f "$out/lib/libgsl.la" "$out/lib/libgslcblas.la"
  '';

  meta = {
    description = "Static GNU Scientific Library cross-compiled for the LibrePaint iPadOS target";
    inherit (gsl.meta) license;
  };
}
