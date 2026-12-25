{
  giflib,
  mkIOSAutotoolsPackage,
  packageSpec,
}:

mkIOSAutotoolsPackage {
  pname = "giflib-ios";
  inherit (packageSpec) version;
  src = giflib.src;

  skipConfigure = true;
  makeTargets = packageSpec.make_targets;
  # The header and static library targets install what consumers link. The
  # Makefile takes the prefix from PREFIX, and make expands $(out) from the
  # build environment.
  installTargets = [
    [
      "install-include"
      "install-static-lib"
      "PREFIX=$(out)"
    ]
  ];

  requiredPaths = [
    "include/gif_lib.h"
    "lib/libgif.a"
  ];
  staticArchives = [ "lib/libgif.a" ];

  meta = {
    description = "Static giflib cross-compiled for the Krita iPadOS target";
    inherit (giflib.meta) license;
  };
}
