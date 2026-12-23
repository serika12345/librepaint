{
  lib,
  libaom-ios,
  libde265-ios,
  libheif,
  mkIOSCMakePackage,
  packageSpec,
  x265-ios,
}:

assert lib.assertMsg (
  libheif.version == packageSpec.version
) "libheif source version ${libheif.version} does not match iOS manifest ${packageSpec.version}";
assert lib.assertMsg (
  packageSpec.dependencies == [
    "libde265"
    "x265"
    "libaom"
  ]
) "libheif iOS manifest target dependencies changed";

mkIOSCMakePackage {
  pname = "libheif-ios";
  inherit (packageSpec) version;
  src = libheif.src;

  targetDependencies = [
    libde265-ios
    x265-ios
    libaom-ios
  ];
  cmakeFlags = packageSpec.cmake_args;
  enableTargetPkgConfig = true;

  # The static library links the built-in AOM backend through AOM::aom, and
  # upstream installs the exported targets as the package configuration
  # itself. The patch installs them as libheif-targets.cmake behind a
  # configuration that loads the AOM package first.
  patches = [ ../patches/libheif-static-config-dependencies.patch ];

  requiredPaths =
    packageSpec.required_paths
    ++ packageSpec.artifacts
    ++ [
      "lib/cmake/libheif/libheif-targets.cmake"
    ];
  inspectAllAppleObjects = true;

  postInstallCheck = ''
    cmake_dir="$out/lib/cmake/libheif"
    config="$cmake_dir/libheif-config.cmake"
    targets="$cmake_dir/libheif-targets.cmake"
    grep -Fxq 'if (TRUE)' "$config"
    grep -Fxq '    find_dependency(AOM CONFIG)' "$config"
    grep -Fxq 'include("''${CMAKE_CURRENT_LIST_DIR}/libheif-targets.cmake")' "$config"
    grep -Fq '$<LINK_ONLY:AOM::aom>' "$targets"
    if grep -R -F -q '${libaom-ios}/lib/libaom.a' "$cmake_dir"; then
      echo "error: $cmake_dir names the libaom archive instead of AOM::aom" >&2
      exit 1
    fi
    test -f "${libaom-ios}/lib/cmake/AOM/AOMConfig.cmake"
  '';

  meta = {
    description = "Static HEIF/AVIF codec cross-compiled for the Krita iPadOS target";
    inherit (libheif.meta) license;
  };
}
