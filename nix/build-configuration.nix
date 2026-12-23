# The resolved CMake configuration of an application derivation, without its
# compilation.  scripts/check-build-configuration.py compares it with the
# incremental build tree of the same platform.
{ application }:

application.overrideAttrs (old: {
  pname = "${old.pname}-configuration";
  outputs = [ "out" ];
  dontBuild = true;
  installPhase = ''
    mkdir -p "$out"
    cp CMakeCache.txt feature-summary.txt "$out/"
    cp --parents CMakeFiles/TargetDirectories.txt "$out/"
    find . \( -name CMakeFiles -o -name '*_autogen' \) -prune -o \
      \( -name cmake_install.cmake -o -name KoConfig.h -o -name 'config*.h' \) -type f \
      -exec cp --parents {} "$out/" \;
  '';
  dontFixup = true;
  # The checks of the application inspect the installed application, which
  # this derivation does not build.
  doInstallCheck = false;
})
