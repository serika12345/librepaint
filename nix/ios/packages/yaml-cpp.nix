{
  mkIOSCMakePackage,
  packageSpec,
  yaml-cpp,
}:

mkIOSCMakePackage {
  pname = "yaml-cpp-ios";
  inherit (packageSpec) version;
  src = yaml-cpp.src;
  patches = yaml-cpp.patches or [ ];
  cmakeFlags = packageSpec.cmake_args;

  requiredPaths = packageSpec.required_paths ++ packageSpec.artifacts;
  staticArchives = packageSpec.artifacts;

  meta = {
    description = "Static yaml-cpp cross-compiled for the Krita iPadOS target";
    inherit (yaml-cpp.meta) license;
  };
}
