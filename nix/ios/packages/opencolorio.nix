{
  expat-ios,
  imath-ios,
  minizip-ng-ios,
  mkIOSCMakePackage,
  opencolorio,
  packageSpec,
  pystring-ios,
  yaml-cpp-ios,
  zlib-ios,
}:

mkIOSCMakePackage {
  pname = "opencolorio-ios";
  inherit (opencolorio) version;
  src = opencolorio.src;
  patches = (opencolorio.patches or [ ]) ++ [ ../patches/opencolorio-ios-system-monitor.patch ];

  targetDependencies = [
    expat-ios
    imath-ios
    yaml-cpp-ios
    pystring-ios
    minizip-ng-ios
    zlib-ios
  ];
  cmakeFlags = packageSpec.cmake_args ++ [
    "-Dminizip-ng_INCLUDE_DIR=${minizip-ng-ios}/include/minizip-ng"
  ];
  enableTargetPkgConfig = true;

  requiredPaths = packageSpec.required_paths ++ packageSpec.artifacts;
  inspectAllAppleObjects = true;

  meta = {
    description = "Static OpenColorIO cross-compiled for the Krita iPadOS target";
    inherit (opencolorio.meta) license;
  };
}
