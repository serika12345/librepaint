{
  fetchurl,
  lib,
  mkIOSCMakePackage,
}:

let
  version = "2.32.10";
in
# nixpkgs provides SDL2 through sdl2-compat, which loads SDL3 at run time and
# has no static form. The last SDL2 release series is built from its own
# source for the audio output of MLT.
mkIOSCMakePackage {
  pname = "sdl2-ios";
  inherit version;
  src = fetchurl {
    url = "https://github.com/libsdl-org/SDL/releases/download/release-${version}/SDL2-${version}.tar.gz";
    sha256 = "0rairall0w18hffphpg2ndli2i5d4sdrx1x6cmf5717h632r6naz";
  };

  # The CoreAudio driver is Objective-C.
  enableFullAppleToolchain = true;

  # MLT uses the audio subsystem only, as on Android.
  cmakeFlags = [
    "-DSDL_SHARED=OFF"
    "-DSDL_STATIC=ON"
    "-DSDL_TEST=OFF"
    "-DSDL_VIDEO=OFF"
    "-DSDL_RENDER=OFF"
    "-DSDL_HAPTIC=OFF"
    "-DSDL_JOYSTICK=OFF"
    "-DSDL_HIDAPI=OFF"
    "-DSDL_SENSOR=OFF"
    "-DSDL_MISC=OFF"
    "-DSDL_POWER=OFF"
    "-DSDL_LOCALE=OFF"
    "-DSDL_FILESYSTEM=OFF"
  ];

  requiredPaths = [
    "include/SDL2/SDL.h"
    "lib/libSDL2.a"
    "lib/cmake/SDL2/SDL2Config.cmake"
    "lib/pkgconfig/sdl2.pc"
  ];
  inspectAllAppleObjects = true;

  postInstall = ''
    rm -rf "$out/bin" "$out/share"
  '';

  meta = {
    description = "Static SDL2 audio runtime cross-compiled for the LibrePaint iPadOS target";
    license = lib.licenses.zlib;
  };
}
