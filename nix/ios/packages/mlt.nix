{
  fetchurl,
  ffmpeg-ios,
  lib,
  mkIOSCMakePackage,
  pkg-config,
  sdl2-ios,
  toolchain,
}:

let
  version = "7.38.0";
  modules = [
    "core"
    "avformat"
    "plus"
    "sdl2"
  ];
  targetFlags = "-arch ${toolchain.architecture} -isysroot ${toolchain.sdkRoot} -miphoneos-version-min=${toolchain.deploymentTarget}";
in
# The release, the two upstream-recipe patches and the module set follow the
# Android build. iPadOS applications cannot load the modules as shared
# objects, so mlt-static-modules.patch builds them as static libraries and
# registers them by name; this derivation merges them into libmlt-7.a.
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
  ];

  postInstall = ''
    # The framework has C++ sources (subtitles), so consumers link libc++.
    # One archive carries the framework and the modules, so the consumer
    # links every registration function that mlt_repository_init calls.
    module_archives=()
    for module in ${lib.escapeShellArgs modules}; do
      archive="$out/lib/libmlt$module.a"
      test -f "$archive"
      module_archives+=("$archive")
    done
    ${toolchain.toolchainDir}/libtool -static -o "$NIX_BUILD_TOP/libmlt-merged.a" \
      "$out/lib/libmlt-7.a" "''${module_archives[@]}"
    mv "$NIX_BUILD_TOP/libmlt-merged.a" "$out/lib/libmlt-7.a"
    rm -f "''${module_archives[@]}"
    rm -rf "$out/lib/mlt" "$out/bin"

    # The exported CMake targets describe a framework without its modules.
    # This package file names the merged archive and the static FFmpeg and
    # SDL2 link interface instead.
    link_flags="$(pkg-config --static --libs \
      libavformat libavfilter libavcodec libswscale libswresample libavutil sdl2)"
    link_list="$(sed -E \
      -e 's/-framework +([A-Za-z0-9_]+)/-Wl,-framework,\1/g' \
      -e 's/ +/;/g' -e 's/^;//' -e 's/;$//' <<<"$link_flags")"
    printf '%s\n' "$link_flags" > "$out/lib/cmake/Mlt7/link-flags.txt"
    rm -f "$out"/lib/cmake/Mlt7/Mlt7Targets*.cmake
    cat > "$out/lib/cmake/Mlt7/Mlt7Config.cmake" <<EOF
    # Static MLT for iPadOS: the framework and its modules in one archive.
    if(NOT TARGET Mlt7::mlt)
      add_library(Mlt7::mlt STATIC IMPORTED)
      set_target_properties(Mlt7::mlt PROPERTIES
        IMPORTED_LOCATION "$out/lib/libmlt-7.a"
        IMPORTED_LINK_INTERFACE_LANGUAGES "C"
        INTERFACE_INCLUDE_DIRECTORIES "$out/include;$out/include/mlt-7"
        INTERFACE_LINK_LIBRARIES "$link_list;c++"
      )
      add_library(Mlt7::mlt++ STATIC IMPORTED)
      set_target_properties(Mlt7::mlt++ PROPERTIES
        IMPORTED_LOCATION "$out/lib/libmlt++-7.a"
        IMPORTED_LINK_INTERFACE_LANGUAGES "CXX"
        INTERFACE_INCLUDE_DIRECTORIES "$out/include/mlt-7;$out/include/mlt-7/mlt++"
        INTERFACE_LINK_LIBRARIES "Mlt7::mlt"
      )
    endif()
    EOF
  '';

  postInstallCheck = ''
    exported_symbols="$(${toolchain.nm} -gU "$out/lib/libmlt-7.a")"
    for symbol in mlt_factory_init ${lib.concatMapStringsSep " " (module: "mlt_register_${module}") modules}; do
      if ! grep -Eq "[[:space:]]T[[:space:]]+_$symbol$" <<<"$exported_symbols"; then
        echo "error: libmlt-7.a omits $symbol" >&2
        exit 1
      fi
    done

    # Link an iPadOS executable against the merged archive: a missing or
    # duplicated symbol among the modules fails here, before the application.
    cat > "$NIX_BUILD_TOP/mlt-link-check.c" <<'EOF'
    #include <framework/mlt.h>
    int main(void)
    {
        return mlt_factory_init(NULL) == NULL;
    }
    EOF
    ${toolchain.cc} ${targetFlags} \
      -I"$out/include/mlt-7" \
      "$NIX_BUILD_TOP/mlt-link-check.c" \
      "$out/lib/libmlt-7.a" \
      $(cat "$out/lib/cmake/Mlt7/link-flags.txt") -lc++ \
      -o "$NIX_BUILD_TOP/mlt-link-check"
    rm -f "$out/lib/cmake/Mlt7/link-flags.txt"
  '';

  meta = {
    description = "Static MLT framework and modules cross-compiled for the LibrePaint iPadOS target";
    license = lib.licenses.gpl3Plus;
  };
}
