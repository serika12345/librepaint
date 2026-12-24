{
  autoreconfHook,
  lcms2-ios,
  libraw,
  libtool,
  mkIOSAutotoolsPackage,
  packageSpec,
  pkg-config,
}:

mkIOSAutotoolsPackage {
  pname = "libraw-ios";
  inherit (packageSpec) version;
  src = libraw.src;

  targetDependencies = [ lcms2-ios ];
  configureFlags = packageSpec.configure_args;
  nativeBuildInputs = [
    autoreconfHook
    libtool
    pkg-config
  ];
  preConfigure = ''
    autoreconf -fiv
  '';

  requiredPaths = packageSpec.required_paths ++ packageSpec.artifacts;
  staticArchives = packageSpec.artifacts;

  postInstall = ''
    rm -f "$out/lib/libraw.la" "$out/lib/libraw_r.la"
  '';

  meta = {
    description = "Static LibRaw cross-compiled for the Krita iPadOS target";
    inherit (libraw.meta) license;
  };
}
