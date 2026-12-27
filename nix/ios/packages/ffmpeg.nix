{
  ffmpeg,
  lib,
  libwebp-ios,
  mkIOSAutotoolsPackage,
  toolchain,
  zlib-ios,
}:

let
  # The in-process encoder writes GIF, WebP and APNG and MLT reads audio, so
  # only those codecs of the mobile allowlist are enabled; AVFoundation
  # encodes video.
  ffmpegPolicy = import ../../ffmpeg/policy.nix { inherit lib; };
  libraries = [
    "avcodec"
    "avfilter"
    "avformat"
    "avutil"
    "swresample"
    "swscale"
  ];
in
# The Android build pins the same FFmpeg major release for MLT 7.38, which
# reads AVCodec fields that FFmpeg 9 removed.
assert lib.assertMsg (
  lib.versions.major ffmpeg.version == "8"
) "FFmpeg for iPadOS must stay on the major release that MLT 7.38 supports";

mkIOSAutotoolsPackage {
  pname = "ffmpeg-ios";
  inherit (ffmpeg) version src;

  targetDependencies = [
    zlib-ios
    libwebp-ios
  ];

  # FFmpeg's configure is its own script: it rejects the Autoconf options
  # that the shared configure step passes, so it runs from this hook with the
  # toolchain environment that the step has prepared.
  skipConfigure = true;
  postConfigure = ''
    ./configure \
      --prefix="$out" \
      --target-os=darwin \
      --arch=arm64 \
      --enable-cross-compile \
      --cc="$CC" \
      --cxx="$CXX" \
      --ar="$AR" \
      --nm="$NM" \
      --ranlib="$RANLIB" \
      --strip="$STRIP" \
      --host-cc="$CC_FOR_BUILD" \
      --extra-cflags="$CFLAGS $CPPFLAGS" \
      --extra-ldflags="$LDFLAGS" \
      --pkg-config="$PKG_CONFIG" \
      --pkg-config-flags=--static \
      --disable-shared \
      --enable-static \
      --enable-pic \
      --disable-debug \
      --disable-autodetect \
      --disable-doc \
      --disable-htmlpages \
      --disable-manpages \
      --disable-podpages \
      --disable-txtpages \
      --disable-programs \
      --disable-avdevice \
      --enable-avcodec \
      --enable-avfilter \
      --enable-avformat \
      --enable-avutil \
      --enable-swresample \
      --enable-swscale \
      --enable-network \
      --enable-zlib \
      --enable-libwebp \
      ${lib.escapeShellArgs (ffmpegPolicy.configureFlags "mobile")}

    ${ffmpegPolicy.checkConfiguredCodecs "mobile"}

    # The recorded configure command line names the external Xcode
    # installation; a fixed description replaces it.
    sed -i 's|^#define FFMPEG_CONFIGURATION .*|#define FFMPEG_CONFIGURATION "iPadOS arm64 static"|' config.h
    sed -i 's|^#define CC_IDENT .*|#define CC_IDENT "Apple clang"|' config.h
  '';

  requiredPaths = [
    "include/libavformat/avformat.h"
  ]
  ++ map (library: "lib/lib${library}.a") libraries
  ++ map (library: "lib/pkgconfig/lib${library}.pc") libraries;
  staticArchives = map (library: "lib/lib${library}.a") libraries;

  # The default install target also copies the API examples to
  # share/ffmpeg; the library and header targets install what consumers link.
  installTargets = [
    [
      "install-libs"
      "install-headers"
    ]
  ];

  postInstallCheck = ''
    if find "$out/lib" -maxdepth 1 -type f \( -name '*.dylib' -o -name '*.so' \) -print -quit | grep -q .; then
      echo "error: FFmpeg output contains a shared library" >&2
      exit 1
    fi
  '';

  meta = {
    description = "Static FFmpeg libraries cross-compiled for the LibrePaint iPadOS target";
    inherit (ffmpeg.meta) license;
  };
}
