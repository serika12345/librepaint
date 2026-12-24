{
  autoreconfHook,
  gettext,
  glib-ios,
  intltool,
  json-c-ios,
  lib,
  libmypaint,
  libtool,
  mkIOSAutotoolsPackage,
  packageSpec,
  pkg-config,
  python3,
}:

assert lib.assertMsg (
  packageSpec.build_system == "autotools"
) "libmypaint iOS manifest build system must be Autotools";
assert lib.assertMsg (
  packageSpec.dependencies == [
    "glib"
    "json-c"
  ]
) "libmypaint iOS manifest target dependencies changed";

mkIOSAutotoolsPackage {
  pname = "libmypaint-ios";
  inherit (packageSpec) version;
  src = libmypaint.src;
  patches = [ ../patches/libmypaint-regular-gettext.patch ];

  targetDependencies = [
    glib-ios
    json-c-ios
  ];
  configureFlags = packageSpec.configure_args;
  nativeBuildInputs = [
    autoreconfHook
    gettext
    intltool
    libtool
    pkg-config
    python3
  ];

  preConfigure = ''
    export AUTOMAKE=automake
    export ACLOCAL=aclocal
    ./autogen.sh
  '';

  requiredPaths = [
    "include/libmypaint/mypaint-brush.h"
    "lib/libmypaint.a"
    "lib/pkgconfig/libmypaint.pc"
  ];
  staticArchives = [ "lib/libmypaint.a" ];

  postInstall = ''
    rm -f "$out/lib/libmypaint.la"
    rm -rf "$out/share"
  '';

  meta = {
    description = "Static libmypaint cross-compiled for the Krita iPadOS target";
    inherit (libmypaint.meta) license;
  };
}
