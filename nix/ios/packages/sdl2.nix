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

  patches = [
    ../patches/sdl2-coreaudio-uikit.patch
    ../patches/sdl2-install-extras.patch
  ];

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
    # The package installs no sdl2-config, sdl2.m4 or license file.
    "-DSDL2_DISABLE_INSTALL_EXTRAS=ON"
  ];

  # SDL_IsTablet calls SDL_IsIPad, which the disabled UIKit video driver
  # defines; without video the tablet query answers false.
  postPatch = ''
    substituteInPlace src/SDL.c \
      --replace-fail "#elif defined(__IPHONEOS__)" \
        "#elif defined(__IPHONEOS__) && defined(SDL_VIDEO_DRIVER_UIKIT)"
  '';

  requiredPaths = [
    "include/SDL2/SDL.h"
    "lib/libSDL2.a"
    "lib/cmake/SDL2/SDL2Config.cmake"
    "lib/pkgconfig/sdl2.pc"
  ];
  inspectAllAppleObjects = true;

  postInstallCheck = ''
    grep -Fq 'LINK_LIBRARY:FRAMEWORK,UIKit' "$out/lib/cmake/SDL2/SDL2staticTargets.cmake"
  '';

  meta = {
    description = "Static SDL2 audio runtime cross-compiled for the LibrePaint iPadOS target";
    license = lib.licenses.zlib;
  };
}
