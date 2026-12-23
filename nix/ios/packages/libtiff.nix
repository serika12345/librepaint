{
  lib,
  libdeflate-ios,
  libjpeg-turbo-ios,
  libtiff,
  mkIOSCMakePackage,
  packageSpec,
  zlib-ios,
}:

assert lib.assertMsg (
  libtiff.version == packageSpec.version
) "libtiff source version ${libtiff.version} does not match iOS manifest ${packageSpec.version}";
assert lib.assertMsg (
  packageSpec.dependencies == [
    "zlib"
    "libjpeg-turbo"
    "libdeflate"
  ]
) "libtiff iOS manifest target dependencies changed";

mkIOSCMakePackage {
  pname = "libtiff-ios";
  inherit (packageSpec) version;
  src = libtiff.src;

  # The static package configuration resolves ZLIB::ZLIB, Deflate::Deflate and
  # JPEG::JPEG, which the exported TIFF::tiff target links. The manifest sets
  # CMath_LIBRARY to m so the export names libm instead of the SDK path.
  patches = [ ../patches/libtiff-static-config-dependencies.patch ];

  targetDependencies = [
    zlib-ios
    libjpeg-turbo-ios
    libdeflate-ios
  ];
  cmakeFlags = packageSpec.cmake_args;

  requiredPaths = [
    "include/tiff.h"
    "include/tiffio.h"
    "lib/libtiff.a"
    "lib/cmake/tiff/tiff-config.cmake"
    "lib/cmake/tiff/tiff-targets.cmake"
    "lib/cmake/tiff/tiff-targets-release.cmake"
  ];
  staticArchives = [ "lib/libtiff.a" ];

  postInstallCheck = ''
    cmake_dir="$out/lib/cmake/tiff"
    config="$cmake_dir/tiff-config.cmake"
    grep -Fxq 'if(NOT "OFF")' "$config"
    grep -Fxq '    if(TRUE AND NOT TARGET ZLIB::ZLIB)' "$config"
    grep -Fxq '        find_dependency(ZLIB)' "$config"
    grep -Fxq '    if(TRUE AND NOT TARGET Deflate::Deflate)' "$config"
    grep -Fxq '        find_dependency(libdeflate CONFIG)' "$config"
    grep -Fxq '    if(TRUE AND NOT TARGET JPEG::JPEG)' "$config"
    grep -Fxq '        find_dependency(libjpeg-turbo CONFIG)' "$config"
    grep -Fq \
      'INTERFACE_LINK_LIBRARIES "\$<LINK_ONLY:ZLIB::ZLIB>;\$<LINK_ONLY:Deflate::Deflate>;\$<LINK_ONLY:JPEG::JPEG>;\$<LINK_ONLY:m>"' \
      "$cmake_dir/tiff-targets.cmake"

    # The package configuration loads the CMake packages of these libraries.
    test -f "${libdeflate-ios}/lib/cmake/libdeflate/libdeflate-config.cmake"
    test -f "${libjpeg-turbo-ios}/lib/cmake/libjpeg-turbo/libjpeg-turboConfig.cmake"
  '';

  meta = {
    description = "Static libtiff cross-compiled for the Krita iPadOS target";
    inherit (libtiff.meta) license;
  };
}
