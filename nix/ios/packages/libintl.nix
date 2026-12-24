{
  gettext,
  lib,
  mkIOSAutotoolsPackage,
  packageSpec,
  perl,
  toolchain,
}:

mkIOSAutotoolsPackage {
  pname = "libintl-ios";
  inherit (packageSpec) version;
  src = gettext.src;

  nativeBuildInputs = [
    gettext
    perl
  ];

  preConfigure = ''
    cd ${lib.escapeShellArg packageSpec.source_subdir}
  '';

  configureCache = packageSpec.configure_cache;
  configureFlags = packageSpec.configure_args;
  makeTargets = packageSpec.make_targets;
  installTargets = packageSpec.make_install_targets;

  requiredPaths = [
    "include/libintl.h"
    "lib/libintl.a"
    "lib/pkgconfig/intl.pc"
  ];

  staticArchives = [ "lib/libintl.a" ];

  postInstall = ''
    rm -f "$out/lib/libintl.la"
    install -Dm644 ${../pkgconfig/intl.pc} "$out/lib/pkgconfig/intl.pc"
  '';

  postInstallCheck = ''
    if test -d "$out/bin"; then
      echo "error: target-only libintl output contains command-line tools" >&2
      exit 1
    fi
    unexpected_library="$(find "$out/lib" -maxdepth 1 -type f \( \
      -name '*.a' ! -name 'libintl.a' -o \
      -name '*.la' -o -name '*.dylib' -o -name '*.so' -o -name '*.so.*' \
    \) -print -quit)"
    if test -n "$unexpected_library"; then
      echo "error: target-only libintl output contains an unexpected library: $unexpected_library" >&2
      exit 1
    fi
  '';

  meta = {
    description = "Minimal static GNU libintl runtime for Krita on iPadOS";
    license = lib.licenses.lgpl21Plus;
  };
}
