{
  gsl,
  lib,
  mkIOSAutotoolsPackage,
  packageSpec,
  toolchain,
}:

assert lib.assertMsg (
  gsl.version == packageSpec.version
) "GSL source version ${gsl.version} does not match iOS manifest ${packageSpec.version}";
assert lib.assertMsg (
  packageSpec.build_system == "autotools"
) "GSL iOS manifest build system must be Autotools";
assert lib.assertMsg (
  packageSpec.dependencies == [ ]
) "GSL iOS manifest unexpectedly gained target dependencies";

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

  postInstallCheck = ''
    exported_symbols="$(${toolchain.toolchainDir}/nm -gU "$out/lib/libgsl.a")"
    for symbol in \
      _gsl_multimin_fminimizer_alloc \
      _gsl_multimin_fminimizer_iterate \
      _gsl_vector_alloc; do
      if ! grep -Eq "[[:space:]]T[[:space:]]+$symbol$" <<<"$exported_symbols"; then
        echo "error: libgsl.a omits public symbol $symbol" >&2
        exit 1
      fi
    done
  '';

  meta = {
    description = "Static GNU Scientific Library cross-compiled for the LibrePaint iPadOS target";
    inherit (gsl.meta) license;
  };
}
