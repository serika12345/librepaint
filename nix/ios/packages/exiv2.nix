{
  exiv2,
  mkIOSCMakePackage,
  packageSpec,
  toolchain,
  zlib-ios,
}:

mkIOSCMakePackage {
  pname = "exiv2-ios";
  inherit (packageSpec) version;
  src = exiv2.src;

  # The pkg-config file derives its prefix from its own location, and the
  # manual page of the disabled command is not installed.
  patches = [ ../patches/exiv2-relocatable-pkg-config.patch ];

  targetDependencies = [ zlib-ios ];

  # The static-library try_compile classifies the SDK iconv as part of the C
  # library, although iOS executables link it from libiconv. Naming the
  # library makes Exiv2 link Iconv::Iconv, write -liconv into exiv2.pc and
  # resolve Iconv in its package configuration.
  cmakeFlags = [
    "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=TRUE"
    "-DIconv_LIBRARY:STRING=iconv"
  ]
  ++ packageSpec.cmake_args;

  requiredPaths = [
    "include/exiv2/basicio.hpp"
    "include/exiv2/bmffimage.hpp"
    "include/exiv2/exif.hpp"
    "include/exiv2/exiv2.hpp"
    "include/exiv2/exiv2lib_export.h"
    "include/exiv2/exv_conf.h"
    "include/exiv2/image.hpp"
    "include/exiv2/jpgimage.hpp"
    "include/exiv2/pngimage.hpp"
    "include/exiv2/types.hpp"
    "include/exiv2/version.hpp"
    "lib/libexiv2.a"
    "lib/cmake/exiv2/exiv2Config.cmake"
    "lib/cmake/exiv2/exiv2ConfigVersion.cmake"
    "lib/cmake/exiv2/exiv2Targets.cmake"
    "lib/cmake/exiv2/exiv2Targets-release.cmake"
    "lib/pkgconfig/exiv2.pc"
    "nix-support/propagated-build-inputs"
  ];

  staticArchives = [ "lib/libexiv2.a" ];

  postInstallCheck = ''
    if test -d "$out/bin"; then
      echo "error: the library-only Exiv2 output contains executables" >&2
      exit 1
    fi
    if test -e "$out/share/man"; then
      echo "error: the library-only Exiv2 output contains command documentation" >&2
      exit 1
    fi
    if find "$out/lib" -maxdepth 1 \( \
      -name '*.dylib' -o -name '*.so' -o -name '*.so.*' \
    \) -print -quit | grep -q .; then
      echo "error: the static-only Exiv2 output contains a dynamic library" >&2
      exit 1
    fi

    config_header="$out/include/exiv2/exv_conf.h"
    for macro in \
      EXV_ENABLE_BMFF \
      EXV_ENABLE_FILESYSTEM \
      EXV_HAVE_ICONV \
      EXV_HAVE_LENSDATA \
      EXV_HAVE_LIBZ; do
      if ! grep -Eq "^#define[[:space:]]+$macro([[:space:]]|$)" "$config_header"; then
        echo "error: Exiv2 configuration omits required feature macro $macro" >&2
        exit 1
      fi
    done
    for macro in \
      EXV_ENABLE_INIH \
      EXV_ENABLE_NLS \
      EXV_ENABLE_VIDEO \
      EXV_ENABLE_WEBREADY \
      EXV_HAVE_BROTLI \
      EXV_HAVE_XMP_TOOLKIT \
      EXV_USE_CURL; do
      if grep -Eq "^#define[[:space:]]+$macro([[:space:]]|$)" "$config_header"; then
        echo "error: Exiv2 unexpectedly enabled optional feature macro $macro" >&2
        exit 1
      fi
    done

    cmake_dir="$out/lib/cmake/exiv2"
    config="$cmake_dir/exiv2Config.cmake"
    targets="$cmake_dir/exiv2Targets.cmake"
    grep -Fq 'INTERFACE_LINK_LIBRARIES "\$<LINK_ONLY:ZLIB::ZLIB>;\$<LINK_ONLY:Iconv::Iconv>"' "$targets"
    grep -Fq 'if(TRUE) # if(EXV_HAVE_LIBICONV)' "$config"
    grep -Fq 'find_dependency(Iconv REQUIRED)' "$config"

    pc="$out/lib/pkgconfig/exiv2.pc"
    grep -Fxq 'prefix=''${pcfiledir}/../..' "$pc"

    metadata_paths=("$cmake_dir" "$pc")
    for forbidden_path in "$out" "${zlib-ios}" "${exiv2.src}"; do
      if grep -R -a -l -F "$forbidden_path" "''${metadata_paths[@]}"; then
        echo "error: Exiv2 package metadata embeds forbidden path: $forbidden_path" >&2
        exit 1
      fi
    done
    if grep -R -a -l -F '${exiv2.src}' "$out"; then
      echo "error: Exiv2 output contains its immutable source path" >&2
      exit 1
    fi
  '';

  meta = {
    description = "Static Exiv2 metadata library for the pinned Krita iPadOS target";
    inherit (exiv2.meta) license;
  };
}
