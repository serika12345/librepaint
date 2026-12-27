# The FFmpeg that the Linux, macOS and Windows packages ship as ffmpeg and
# ffprobe and that their MLT links.  It is nixpkgs' ffmpeg_8 limited to the
# desktop codec allowlist, with OpenH264 in place of libx264 for H.264.
# Pass a Windows-trimmed ffmpeg_8 to reuse the same policy there.
{ lib, ffmpeg_8 }:

let
  policy = import ./policy.nix { inherit lib; };
in
(ffmpeg_8.override {
  withOpenh264 = true;
  withX264 = false;
  withX265 = false;
  withXvid = false;
  # LibrePaint runs ffmpeg and ffprobe only.  ffplay and the SDL output device
  # would link SDL, whose PipeWire backend carries a second FFmpeg.
  buildFfplay = false;
  withSdl2 = false;
}).overrideAttrs
  (old: {
    configureFlags = (old.configureFlags or [ ]) ++ policy.configureFlags "desktop";
    postConfigure =
      (old.postConfigure or "")
      + "\n"
      + policy.checkConfiguredCodecs "desktop"
      # H.264 export uses the OpenH264 encoder, and configure only warns when
      # it is unavailable.
      + ''
        grep -q '&ff_libopenh264_encoder,' libavcodec/codec_list.c || {
          echo "error: FFmpeg has no libopenh264 encoder for H.264 export" >&2
          exit 1
        }
      '';
  })
