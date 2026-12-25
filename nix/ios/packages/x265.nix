{
  mkIOSCMakePackage,
  packageSpec,
  x265,
}:

mkIOSCMakePackage {
  pname = "x265-ios";
  inherit (x265) version;
  src = x265.src;
  sourceRoot = "x265_${x265.version}/${packageSpec.source_subdir}";
  patches = x265.patches or [ ];
  cmakeFlags = packageSpec.cmake_args;

  postPatch = ''
    substituteInPlace cmake/Version.cmake \
      --replace-fail "unknown" "${x265.version}" \
      --replace-fail "0.0" "${x265.version}"
  '';

  requiredPaths = packageSpec.required_paths ++ packageSpec.artifacts;
  staticArchives = packageSpec.artifacts;

  meta = {
    description = "Static x265 HEVC encoder cross-compiled for the Krita iPadOS target";
    inherit (x265.meta) license;
  };
}
