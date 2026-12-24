{
  lib,
  mkIOSCMakePackage,
  packageSpec,
  toolchain,
  xsimd,
}:

assert lib.assertMsg (
  packageSpec.dependencies == [ ]
) "xsimd iOS manifest unexpectedly gained target dependencies";

mkIOSCMakePackage {
  pname = "xsimd-ios";
  inherit (packageSpec) version;
  src = xsimd.src;

  cmakeFlags = packageSpec.cmake_args;

  requiredPaths = [
    "include/xsimd/xsimd.hpp"
    "include/xsimd/config/xsimd_config.hpp"
    "share/cmake/xsimd/xsimdConfig.cmake"
    "share/cmake/xsimd/xsimdConfigVersion.cmake"
    "share/cmake/xsimd/xsimdTargets.cmake"
    "share/pkgconfig/xsimd.pc"
  ];

  postInstallCheck = ''
    if test -d "$out/bin" || find "$out" -type f \( -name '*.a' -o -name '*.dylib' \) -print -quit | grep -q .; then
      echo "error: the header-only xsimd output contains a tool or library" >&2
      exit 1
    fi
  '';

  meta = {
    description = "xsimd headers configured for the pinned Krita iPadOS target";
    inherit (xsimd.meta) license;
  };
}
