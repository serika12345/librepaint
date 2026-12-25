{
  brotli,
  mkIOSCMakePackage,
  packageSpec,
}:

mkIOSCMakePackage {
  pname = "brotli-ios";
  inherit (brotli) version;
  src = brotli.src;
  cmakeFlags = packageSpec.cmake_args;

  requiredPaths = packageSpec.required_paths ++ packageSpec.artifacts;
  staticArchives = packageSpec.artifacts;

  meta = {
    description = "Static Brotli cross-compiled for the Krita iPadOS target";
    inherit (brotli.meta) license;
  };
}
