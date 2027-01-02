# MLT for the Linux and macOS packages.  LibrePaint's animation playback uses
# MLT's core, its FFmpeg producer, the count producer of the plus module, which
# times playback without audio, and the SDL2 audio module only (see
# docs/architecture/DEPENDENCIES.md), so the other modules and their OpenCV,
# frei0r and Qt dependencies stay out.  It links the desktop FFmpeg so that
# the package carries one FFmpeg limited to the codec allowlist.
{
  lib,
  stdenv,
  mlt,
  ffmpeg,
  fftw,
  SDL2,
  cmake,
  pkg-config,
  which,
  libx11,
}:

mlt.overrideAttrs (old: {
  nativeBuildInputs = [
    cmake
    pkg-config
    which
  ];
  buildInputs = [
    ffmpeg
    # The dance and fft filters of the plus module, as in upstream Krita.
    fftw
    SDL2
  ]
  # MLT's SDL2 module calls XInitThreads on X11 systems.
  ++ lib.optionals stdenv.hostPlatform.isLinux [ libx11 ];
  cmakeFlags = lib.filter (flag: !(lib.hasInfix "MOD_" flag)) (old.cmakeFlags or [ ]) ++ [
    "-DMOD_AVFORMAT=ON"
    "-DMOD_SDL2=ON"
    "-DMOD_DECKLINK=OFF"
    "-DMOD_FREI0R=OFF"
    "-DMOD_GDK=OFF"
    "-DMOD_GLAXNIMATE_QT6=OFF"
    "-DMOD_JACKRACK=OFF"
    "-DMOD_KDENLIVE=OFF"
    "-DMOD_MOVIT=OFF"
    "-DMOD_NDI=OFF"
    "-DMOD_NORMALIZE=OFF"
    "-DMOD_OLDFILM=OFF"
    "-DMOD_OPENCV=OFF"
    "-DMOD_OPENFX=OFF"
    "-DMOD_PLUS=ON"
    "-DMOD_PLUSGPL=OFF"
    "-DMOD_QT6=OFF"
    "-DMOD_RESAMPLE=OFF"
    "-DMOD_RNNOISE=OFF"
    "-DMOD_RTAUDIO=OFF"
    "-DMOD_RUBBERBAND=OFF"
    "-DMOD_SDL1=OFF"
    "-DMOD_SOX=OFF"
    "-DMOD_SPATIALAUDIO=OFF"
    "-DMOD_VIDSTAB=OFF"
    "-DMOD_VORBIS=OFF"
    "-DMOD_XINE=OFF"
    "-DMOD_XML=OFF"
  ];
  # melt's wrapper adds frei0r and LADSPA plugin paths for modules that this
  # build leaves out.
  preFixup = "";
})
