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

  # The install targets take the libraries, headers and pkg-config files and
  # leave out the copyright, license and changelog files of share/doc/libraw.
  installTargets = [
    [
      "install-libLTLIBRARIES"
      "install-nobase_includeHEADERS"
      "install-pkgconfigDATA"
    ]
  ];

  requiredPaths = packageSpec.required_paths ++ packageSpec.artifacts;
  staticArchives = packageSpec.artifacts;

  meta = {
    description = "Static LibRaw cross-compiled for the Krita iPadOS target";
    inherit (libraw.meta) license;
  };
}
