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
    grep -Fq \
      'INTERFACE_LINK_LIBRARIES "\$<LINK_ONLY:ZLIB::ZLIB>;\$<LINK_ONLY:Deflate::Deflate>;\$<LINK_ONLY:JPEG::JPEG>;\$<LINK_ONLY:m>"' \
      "$cmake_dir/tiff-targets.cmake"
  '';

  meta = {
    description = "Static libtiff cross-compiled for the Krita iPadOS target";
    inherit (libtiff.meta) license;
  };
}
