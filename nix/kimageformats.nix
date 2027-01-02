# KImageFormats with the formats of upstream Krita's build, which leaves out
# AVIF, HEIF, JPEG XL, OpenEXR and RAW; the application reads those through
# its own import filters. QImageReader reads patterns and reference images in
# the other formats through these plugins.
{ lib, kdePackages }:
kdePackages.kimageformats.overrideAttrs (old: {
  buildInputs = lib.filter (
    input:
    !lib.elem (lib.getName input) [
      "libavif"
      "libheif"
      "libjxl"
      "libraw"
      "openexr"
    ]
  ) old.buildInputs;
  cmakeFlags = lib.remove "-DKIMAGEFORMATS_HEIF=1" (old.cmakeFlags or [ ]);
})
// {
  # mkKdeDerivation attaches meta after mkDerivation; overrideAttrs drops it.
  inherit (kdePackages.kimageformats) meta;
}
