{
  lib,
  eigen,
  mkIOSCMakePackage,
  packageSpec,
  toolchain,
}:

assert lib.assertMsg (
  packageSpec.dependencies == [ ]
) "Eigen iOS manifest unexpectedly gained target dependencies";

mkIOSCMakePackage {
  pname = "eigen-ios";
  inherit (packageSpec) version;
  src = eigen.src;

  cmakeFlags = packageSpec.cmake_args;

  requiredPaths = [
    "include/eigen3/Eigen/Core"
    "share/eigen3/cmake/Eigen3Config.cmake"
    "share/eigen3/cmake/Eigen3ConfigVersion.cmake"
    "share/eigen3/cmake/Eigen3Targets.cmake"
    "share/pkgconfig/eigen3.pc"
  ];

  meta = {
    description = "Eigen headers configured for the pinned Krita iPadOS target";
    inherit (eigen.meta) license;
  };
}
