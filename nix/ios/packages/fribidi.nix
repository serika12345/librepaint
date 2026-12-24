{
  fribidi,
  lib,
  mkIOSMesonPackage,
  packageSpec,
  toolchain,
}:

assert lib.assertMsg (
  packageSpec.build_system == "meson"
) "FriBidi iOS manifest build system must be Meson";
assert lib.assertMsg (
  packageSpec.dependencies == [ ]
) "FriBidi must remain independent of other target packages";
assert lib.assertMsg (
  packageSpec.meson_args == [
    "-Ddeprecated=true"
    "-Ddocs=false"
    "-Dbin=false"
    "-Dtests=false"
  ]
) "FriBidi iOS Meson feature contract changed";

mkIOSMesonPackage {
  pname = "fribidi-ios";
  inherit (packageSpec) version;
  src = fribidi.src;

  mesonFlags = packageSpec.meson_args;

  requiredPaths = [
    "include/fribidi/fribidi.h"
    "include/fribidi/fribidi-brackets.h"
    "include/fribidi/fribidi-config.h"
    "include/fribidi/fribidi-unicode-version.h"
    "lib/libfribidi.a"
    "lib/pkgconfig/fribidi.pc"
  ];

  staticArchives = [ "lib/libfribidi.a" ];

  postInstallCheck = ''
    if test -d "$out/bin"; then
      echo "error: target-only FriBidi output contains command-line tools" >&2
      exit 1
    fi
    if test -d "$out/share/man"; then
      echo "error: target-only FriBidi output contains manual pages" >&2
      exit 1
    fi
    unexpected_library="$(find "$out/lib" -maxdepth 1 -type f \( \
      -name '*.a' ! -name 'libfribidi.a' -o \
      -name '*.dylib' -o -name '*.so' -o -name '*.so.*' -o -name '*.la' \
    \) -print -quit)"
    if test -n "$unexpected_library"; then
      echo "error: target-only FriBidi output contains an unexpected library: $unexpected_library" >&2
      exit 1
    fi

    public_header="$out/include/fribidi/fribidi.h"
    grep -Fq '# include "fribidi-deprecated.h"' "$public_header"
  '';

  meta = {
    description = "Minimal static GNU FriBidi runtime for Krita on iPadOS";
    license = lib.licenses.lgpl21Plus;
  };
}
