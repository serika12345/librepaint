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
  installTargets = [ ];

  requiredPaths = [
    "include/gif_lib.h"
    "lib/libgif.a"
  ];
  staticArchives = [ "lib/libgif.a" ];

  postInstall = ''
    mkdir -p "$out/include" "$out/lib"
    cp gif_lib.h "$out/include/gif_lib.h"
    cp libgif.a "$out/lib/libgif.a"
  '';

  meta = {
    description = "Static giflib cross-compiled for the Krita iPadOS target";
    inherit (giflib.meta) license;
  };
}
