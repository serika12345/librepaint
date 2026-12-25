{
  libunibreak,
  mkIOSCMakePackage,
  packageSpec,
}:

mkIOSCMakePackage {
  pname = "libunibreak-ios";
  inherit (libunibreak) version;

  # The repository wrapper defines the minimal target build. Keep the pinned
  # upstream tree as a separate Nix input so changes to either side invalidate
  # the derivation independently.
  src = ../../../packaging/ios/deps/libunibreak;

  cmakeFlags = [
    "-DLIBUNIBREAK_SOURCE_DIR=${libunibreak.src}"
  ];

  requiredPaths = [
    "include/eastasianwidthdef.h"
    "include/graphemebreak.h"
    "include/linebreak.h"
    "include/linebreakdef.h"
    "include/unibreakbase.h"
    "include/unibreakdef.h"
    "include/wordbreak.h"
    "lib/libunibreak.a"
    "lib/pkgconfig/libunibreak.pc"
  ];

  staticArchives = [ "lib/libunibreak.a" ];

  postInstallCheck = ''
    if find "$out/lib" -maxdepth 1 -name 'libunibreak*.dylib' -print -quit | grep -q .; then
      echo "error: the static-only libunibreak output contains a dynamic library" >&2
      exit 1
    fi

    pc="$out/lib/pkgconfig/libunibreak.pc"
    if grep -Fq '${libunibreak.src}' "$pc"; then
      echo "error: libunibreak.pc embeds the upstream source path" >&2
      exit 1
    fi
  '';

  meta = {
    description = "Static libunibreak cross-compiled for the pinned Krita iPadOS target";
    inherit (libunibreak.meta) license;
  };
}
