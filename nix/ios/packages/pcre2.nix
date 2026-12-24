{
  mkIOSAutotoolsPackage,
  packageSpec,
  pcre2,
}:

mkIOSAutotoolsPackage {
  pname = "pcre2-ios";
  inherit (packageSpec) version;
  src = pcre2.src;

  configureFlags = packageSpec.configure_args;

  requiredPaths = [
    "include/pcre2.h"
    "lib/libpcre2-8.a"
    "lib/pkgconfig/libpcre2-8.pc"
  ];
  staticArchives = [ "lib/libpcre2-8.a" ];

  postInstall = ''
    rm -f "$out/lib/libpcre2-8.la"
  '';

  meta = {
    description = "Static PCRE2 runtime cross-compiled for the Krita iPadOS target";
    inherit (pcre2.meta) license;
  };
}
