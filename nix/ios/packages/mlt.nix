{
  fetchurl,
  ffmpeg-ios,
  lib,
  mkIOSCMakePackage,
  pkg-config,
  sdl2-ios,
}:

let
  version = "7.38.0";
  modules = [
    "core"
    "avformat"
    "plus"
    "sdl2"
  ];
in
# The release, the two upstream-recipe patches and the module set follow the
# Android build. iPadOS applications cannot load the modules as shared
# objects, so mlt-static-modules.patch builds them as static libraries that
# the framework links and registers by name. MLT's install exports the
# modules with Mlt7::mlt, so consumers link them through that target.
mkIOSCMakePackage {
  pname = "mlt-ios";
  inherit version;
  src = fetchurl {
    url = "https://github.com/mltframework/mlt/releases/download/v${version}/mlt-${version}.tar.gz";
    sha256 = "b8f0a23c89e9250edc5038d745537c382367bf2ad3dad5d5c7cd13b0fe1c4144";
  };

  patches = [
    ../patches/mlt-check-pointers-before-dereferencing.patch
    ../patches/mlt-remove-libavdevice.patch
    ../patches/mlt-static-modules.patch
  ];

  targetDependencies = [
    ffmpeg-ios
    sdl2-ios
  ];
  enableTargetPkgConfig = true;
  nativeBuildInputs = [ pkg-config ];

  cmakeFlags = [
    "-DBUILD_TESTING=OFF"
    "-DRELOCATABLE=OFF"
    "-DMOD_AVFORMAT=ON"
    "-DMOD_DECKLINK=OFF"
    "-DMOD_FREI0R=OFF"
    "-DMOD_GDK=OFF"
    "-DMOD_JACKRACK=OFF"
    "-DMOD_KDENLIVE=OFF"
    "-DMOD_MOVIT=OFF"
    "-DMOD_NORMALIZE=OFF"
    "-DMOD_OLDFILM=OFF"
    "-DMOD_OPENCV=OFF"
    "-DMOD_OPENFX=OFF"
    "-DMOD_PLUS=ON"
    "-DMOD_PLUSGPL=OFF"
    "-DMOD_QT=OFF"
    "-DMOD_QT6=OFF"
    "-DMOD_RESAMPLE=OFF"
    "-DMOD_RTAUDIO=OFF"
    "-DMOD_RUBBERBAND=OFF"
    "-DMOD_SDL2=ON"
    "-DMOD_SOX=OFF"
    "-DMOD_SPATIALAUDIO=OFF"
    "-DMOD_VIDSTAB=OFF"
    "-DMOD_VORBIS=OFF"
    "-DMOD_XINE=OFF"
    "-DMOD_XML=OFF"
    "-DUSE_LV2=OFF"
    "-DUSE_VST2=OFF"
  ];

  requiredPaths = [
    "include/mlt-7/framework/mlt.h"
    "include/mlt-7/mlt++/Mlt.h"
    "lib/libmlt-7.a"
    "lib/libmlt++-7.a"
    "lib/cmake/Mlt7/Mlt7Config.cmake"
    "lib/cmake/Mlt7/Mlt7ConfigVersion.cmake"
    "share/mlt/profiles/dv_pal"
    "share/mlt/core/loader.ini"
  ];
  staticArchives = [
    "lib/libmlt-7.a"
    "lib/libmlt++-7.a"
  ]
  ++ map (module: "lib/libmlt${module}.a") modules;

  meta = {
    description = "Static MLT framework and modules cross-compiled for the LibrePaint iPadOS target";
    license = lib.licenses.gpl3Plus;
  };
}
