{
  glib,
  libffi-ios,
  libintl-ios,
  mkIOSMesonPackage,
  packageSpec,
  pcre2-ios,
  python3,
  zlib-ios,
}:

mkIOSMesonPackage {
  pname = "glib-ios";
  inherit (packageSpec) version;
  src = glib.src;

  targetDependencies = [
    zlib-ios
    libffi-ios
    pcre2-ios
    libintl-ios
  ];
  mesonFlags = packageSpec.meson_args;
  nativeBuildInputs = [ python3 ];
  extraTargetLinkArgs = [
    "-liconv"
    "-framework"
    "CoreFoundation"
  ];
  preConfigure = ''
    patchShebangs tools
  '';

  requiredPaths = [
    "include/glib-2.0/glib.h"
    "include/glib-2.0/gobject/gobject.h"
    "lib/libglib-2.0.a"
    "lib/libgobject-2.0.a"
    "lib/libgmodule-2.0.a"
    "lib/pkgconfig/glib-2.0.pc"
    "lib/pkgconfig/gobject-2.0.pc"
  ];
  staticArchives = [
    "lib/libglib-2.0.a"
    "lib/libgobject-2.0.a"
    "lib/libgmodule-2.0.a"
  ];

  # The devel tag selects the libraries, headers, pkg-config files and data
  # for building against GLib. The bin and bin-devel tags hold the gio,
  # gsettings and code generator programs and their shell completions.
  installTags = [ "devel" ];

  meta = {
    description = "Minimal static GLib runtime cross-compiled for the Krita iPadOS target";
    inherit (glib.meta) license;
  };
}
