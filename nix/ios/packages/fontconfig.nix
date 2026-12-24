{
  expat-ios,
  fontconfig,
  freetype-ios,
  gperf,
  libpng-ios,
  mkIOSAutotoolsPackage,
  packageSpec,
  python3,
  toolchain,
  zlib-ios,
}:

mkIOSAutotoolsPackage {
  pname = "fontconfig-ios";
  inherit (packageSpec) version;
  src = fontconfig.src;

  patches = [ ../patches/fontconfig-autotools-fixes.patch ];

  targetDependencies = [
    expat-ios
    freetype-ios
  ];

  nativeBuildInputs = [
    gperf
    python3
  ];

  configureCache = packageSpec.configure_cache;
  configureFlags = packageSpec.configure_args;
  makeTargets = packageSpec.make_targets;
  installTargets = packageSpec.make_install_targets;

  requiredPaths = [
    "include/fontconfig/fontconfig.h"
    "include/fontconfig/fcfreetype.h"
    "include/fontconfig/fcprivate.h"
    "lib/libfontconfig.a"
    "lib/pkgconfig/fontconfig.pc"
    "nix-support/propagated-build-inputs"
  ];

  staticArchives = [ "lib/libfontconfig.a" ];

  postInstall = ''
    # Libtool archives are neither needed by CMake/pkg-config consumers nor
    # desirable in a relocatable Nix target package.
    rm -f "$out/lib/libfontconfig.la"
  '';

  postInstallCheck = ''
    if test -d "$out/bin" || find "$out/lib" -maxdepth 1 -name 'libfontconfig*.dylib' -print -quit | grep -q .; then
      echo "error: the target-only Fontconfig output contains tools or a dynamic library" >&2
      exit 1
    fi

    pc="$out/lib/pkgconfig/fontconfig.pc"
    for dependency in \
      "${expat-ios}" \
      "${freetype-ios}" \
      "${libpng-ios}" \
      "${zlib-ios}"; do
      if grep -Fq "$dependency" "$pc"; then
        echo "error: fontconfig.pc embeds a dependency store path: $dependency" >&2
        exit 1
      fi
    done

    archive_members="$(${toolchain.ar} -t "$out/lib/libfontconfig.a")"
    if ! grep -Fxq 'fcconffile.o' <<<"$archive_members"; then
      echo "error: libfontconfig.a omits fcconffile.o" >&2
      exit 1
    fi
  '';

  meta = {
    description = "Static Fontconfig cross-compiled for the pinned Krita iPadOS target";
    inherit (fontconfig.meta) license;
  };
}
