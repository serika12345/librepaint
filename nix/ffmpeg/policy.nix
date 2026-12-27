# FFmpeg codec policy shared by every target.
#
# LibrePaint ships only the codecs on openSUSE's legally reviewed FFmpeg lists,
# as Krita's dependency build did.  H.264 is encoded by OpenH264 and no build
# carries libx264, libx265 or Xvid.  codec-allowlist.json holds the lists, and
# docs/architecture/DEPENDENCIES.md records the policy and how to update them.
{ lib }:

let
  profiles = (lib.importJSON ./codec-allowlist.json).profiles;
in
{
  # FFmpeg configure flags that enable only the profile's codecs.  Names that
  # this FFmpeg release or its enabled libraries do not provide are skipped by
  # configure with a warning.  Hardware decoding is disabled because each
  # hwaccel re-enables its software decoder, such as h264 for VA-API, and
  # LibrePaint decodes video frames for import only.
  configureFlags = name: [
    "--disable-encoders"
    "--enable-encoder=${lib.concatStringsSep "," profiles.${name}.encoders}"
    "--disable-decoders"
    "--enable-decoder=${lib.concatStringsSep "," profiles.${name}.decoders}"
    "--disable-hwaccels"
  ];

  # Shell commands, run in the configured FFmpeg source tree, that fail the
  # build when configure enabled a codec outside the profile.  Codecs select
  # other codecs, so the flags above do not bound the enabled set.
  checkConfiguredCodecs =
    name:
    let
      check =
        kind:
        let
          allowed = lib.escapeShellArgs profiles.${name}."${kind}s";
        in
        ''
          enabled=$(sed -n 's/^ *&ff_\(.*\)_${kind},$/\1/p' libavcodec/codec_list.c | sort -u)
          outside=$(comm -23 <(printf '%s\n' "$enabled") <(printf '%s\n' ${allowed} | sort -u))
          if [ -z "$enabled" ] || [ -n "$outside" ]; then
            echo "error: FFmpeg ${kind}s outside the ${name} profile of nix/ffmpeg/codec-allowlist.json:" ''${outside:-none found in libavcodec/codec_list.c} >&2
            exit 1
          fi
        '';
    in
    check "encoder" + check "decoder";
}
