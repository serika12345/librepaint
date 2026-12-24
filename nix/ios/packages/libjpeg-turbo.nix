{
  libjpeg_turbo,
  mkIOSCMakePackage,
  packageSpec,
  toolchain,
}:

mkIOSCMakePackage {
  pname = "libjpeg-turbo-ios";
  inherit (packageSpec) version;
  src = libjpeg_turbo.src;

  cmakeFlags = packageSpec.cmake_args;

  requiredPaths = [
    "include/jconfig.h"
    "include/jerror.h"
    "include/jmorecfg.h"
    "include/jpeglib.h"
    "include/turbojpeg.h"
    "lib/libjpeg.a"
    "lib/libturbojpeg.a"
    "lib/cmake/libjpeg-turbo/libjpeg-turboConfig.cmake"
    "lib/cmake/libjpeg-turbo/libjpeg-turboConfigVersion.cmake"
    "lib/cmake/libjpeg-turbo/libjpeg-turboTargets.cmake"
    "lib/cmake/libjpeg-turbo/libjpeg-turboTargets-release.cmake"
    "lib/pkgconfig/libjpeg.pc"
    "lib/pkgconfig/libturbojpeg.pc"
  ];

  staticArchives = [
    "lib/libjpeg.a"
    "lib/libturbojpeg.a"
  ];

  postInstallCheck = ''
    if test -d "$out/bin"; then
      echo "error: the library-only libjpeg-turbo output contains tools" >&2
      exit 1
    fi
    if find "$out/lib" -maxdepth 1 \( \
      -name '*.dylib' -o -name '*.so' -o -name '*.so.*' \
    \) -print -quit | grep -q .; then
      echo "error: the static-only libjpeg-turbo output contains a dynamic library" >&2
      exit 1
    fi

    config_header="$out/include/jconfig.h"
    grep -Eq '^#define[[:space:]]+JPEG_LIB_VERSION[[:space:]]+80([[:space:]]|$)' "$config_header"

    for archive in "$out/lib/libjpeg.a" "$out/lib/libturbojpeg.a"; do
      if ! grep -a -Fq 'libjpeg-turbo version ${packageSpec.version} (build 19800101)' "$archive"; then
        echo "error: $archive does not contain the deterministic libjpeg-turbo build identity" >&2
        exit 1
      fi
    done
  '';

  meta = {
    description = "Static SIMD-enabled libjpeg-turbo for the pinned Krita iPadOS target";
    inherit (libjpeg_turbo.meta) license;
  };
}
