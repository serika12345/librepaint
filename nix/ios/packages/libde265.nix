{
  libde265,
  mkIOSCMakePackage,
  packageSpec,
}:

mkIOSCMakePackage {
  pname = "libde265-ios";
  inherit (packageSpec) version;
  src = libde265.src;
  cmakeFlags = packageSpec.cmake_args;

  requiredPaths = packageSpec.required_paths ++ packageSpec.artifacts;
  staticArchives = packageSpec.artifacts;

  meta = {
    description = "Static HEVC decoder cross-compiled for the Krita iPadOS target";
    inherit (libde265.meta) license;
  };
}
