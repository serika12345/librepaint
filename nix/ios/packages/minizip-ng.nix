{
  minizip-ng,
  mkIOSCMakePackage,
  packageSpec,
  zlib-ios,
}:

mkIOSCMakePackage {
  pname = "minizip-ng-ios";
  inherit (packageSpec) version;
  src = minizip-ng.src;

  targetDependencies = [ zlib-ios ];
  cmakeFlags = packageSpec.cmake_args;

  requiredPaths = packageSpec.required_paths ++ packageSpec.artifacts;
  staticArchives = packageSpec.artifacts;

  meta = {
    description = "Static minizip-ng cross-compiled for the Krita iPadOS target";
    inherit (minizip-ng.meta) license;
  };
}
