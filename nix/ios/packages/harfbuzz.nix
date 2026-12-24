{
  lib,
  freetype-ios,
  harfbuzz,
  mkIOSCMakePackage,
  packageSpec,
}:

assert lib.assertMsg (
  packageSpec.dependencies == [ "freetype" ]
) "HarfBuzz iOS manifest target dependencies must be exactly [ freetype ]";

mkIOSCMakePackage {
  pname = "harfbuzz-ios";
  inherit (packageSpec) version;
  src = harfbuzz.src;

  # The community-maintained CMake build exports the archive path of FreeType
  # and the SDK framework paths, and its exported file names Threads::Threads
  # without resolving it. The patch links Freetype::Freetype and the
  # frameworks by name, and installs a package configuration that resolves
  # Threads and FreeType before it includes the exported targets.
  patches = [ ../patches/harfbuzz-cmake-package-dependencies.patch ];

  # FreeType is the only direct target dependency. The common builder adds its
  # propagated zlib/libpng closure to the target-only CMake search roots.
  targetDependencies = [ freetype-ios ];

  # Upstream's CMake build does not infer this project-specific switch from
  # CMAKE_SYSTEM_NAME=iOS. It is required to export the three CoreText
  # frameworks instead of attempting to use macOS ApplicationServices.
  cmakeFlags = [
    "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=TRUE"
  ]
  ++ packageSpec.cmake_args;

  requiredPaths = [
    "include/harfbuzz/hb.h"
    "include/harfbuzz/hb-coretext.h"
    "include/harfbuzz/hb-features.h"
    "include/harfbuzz/hb-ft.h"
    "include/harfbuzz/hb-version.h"
    "lib/libharfbuzz.a"
    "lib/cmake/harfbuzz/harfbuzzConfig.cmake"
    "lib/cmake/harfbuzz/harfbuzzTargets.cmake"
    "lib/cmake/harfbuzz/harfbuzzTargets-release.cmake"
    "lib/pkgconfig/harfbuzz.pc"
    "nix-support/propagated-build-inputs"
  ];

  staticArchives = [ "lib/libharfbuzz.a" ];

  postInstallCheck = ''
    features="$out/include/harfbuzz/hb-features.h"
    for feature in CORETEXT FREETYPE; do
      grep -Eq "^#define[[:space:]]+HB_HAS_$feature[[:space:]]+1([[:space:]]|$)" "$features"
    done

    for forbidden_output in \
      "$out/lib/libharfbuzz-gobject.a" \
      "$out/lib/libharfbuzz-icu.a" \
      "$out/lib/libharfbuzz-raster.a" \
      "$out/lib/libharfbuzz-subset.a" \
      "$out/lib/libharfbuzz-vector.a"; do
      if test -e "$forbidden_output"; then
        echo "error: HarfBuzz installed a disabled optional library: $forbidden_output" >&2
        exit 1
      fi
    done

    cmake_dir="$out/lib/cmake/harfbuzz"
    if grep -R -Fq '${freetype-ios}/lib/libfreetype.a' "$cmake_dir"; then
      echo "error: HarfBuzz CMake export retained its raw FreeType archive" >&2
      exit 1
    fi
  '';

  meta = {
    description = "Static HarfBuzz cross-compiled for the pinned Krita iPadOS target";
    inherit (harfbuzz.meta) license;
  };
}
