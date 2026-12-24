{
  brotli-ios,
  lcms2-ios,
  libhwy-ios,
  libjxl,
  mkIOSCMakePackage,
  packageSpec,
}:

mkIOSCMakePackage {
  pname = "libjxl-ios";
  inherit (packageSpec) version;
  src = libjxl.src;

  targetDependencies = [
    brotli-ios
    libhwy-ios
    lcms2-ios
  ];
  cmakeFlags = packageSpec.cmake_args;
  enableTargetPkgConfig = true;

  requiredPaths = packageSpec.required_paths ++ packageSpec.artifacts;
  inspectAllAppleObjects = true;

  meta = {
    description = "Static JPEG XL codec cross-compiled for the Krita iPadOS target";
    inherit (libjxl.meta) license;
  };
}
