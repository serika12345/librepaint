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
  # PCRE2 has no configure option for its programs, its POSIX wrapper library
  # or its manuals. The build makes libpcre2-8 alone, and the install takes
  # that library, pcre2.h and libpcre2-8.pc, which GLib reads.
  makeTargets = packageSpec.make_targets;
  installTargets = packageSpec.make_install_targets;

  requiredPaths = [
    "include/pcre2.h"
    "lib/libpcre2-8.a"
    "lib/pkgconfig/libpcre2-8.pc"
  ];
  staticArchives = [ "lib/libpcre2-8.a" ];

  meta = {
    description = "Static PCRE2 runtime cross-compiled for the Krita iPadOS target";
    inherit (pcre2.meta) license;
  };
}
