{
  lib,
  stdenvNoCC,
  coreutils,
  findutils,
  gnugrep,
  writeText,
}:

{
  pname,
  version,
  src,
  headerTrees,
  generatedFiles ? { },
  requiredPaths ? [ ],
  postInstallCheck ? "",
  targetDependencies ? [ ],
  passthru ? { },
  meta ? { },
}:

let
  targetDependencyPaths = map toString targetDependencies;
  generatedPaths = builtins.attrNames generatedFiles;
  generatedFileEntries = lib.imap0 (index: path: {
    inherit path;
    source = writeText "${pname}-generated-${toString index}" generatedFiles.${path};
  }) generatedPaths;
  copyHeaderTree =
    tree:
    let
      source = lib.escapeShellArg tree.source;
      destination = lib.escapeShellArg tree.destination;
    in
    ''
      source_path=${source}
      destination_path="$out"/${destination}
      mkdir -p "$(dirname "$destination_path")"
      cp -R -- "$source_path" "$destination_path"
    '';
  installGeneratedFile = entry: ''
    generated_path="$out"/${lib.escapeShellArg entry.path}
    install -D -m 0444 -- ${lib.escapeShellArg (toString entry.source)} "$generated_path"
  '';
in

stdenvNoCC.mkDerivation {
  inherit
    pname
    version
    src
    postInstallCheck
    passthru
    ;

  strictDeps = true;
  dontConfigure = true;
  dontBuild = true;
  dontFixup = true;
  dontStrip = true;

  phases = [
    "unpackPhase"
    "installPhase"
    "installCheckPhase"
  ];

  nativeBuildInputs = [
    coreutils
    findutils
    gnugrep
  ];

  # A dependent header package is still independent of Xcode, but its output
  # closure must retain every pure header dependency when copied through a
  # binary cache. The explicit nix-support file is needed because this minimal
  # builder intentionally omits stdenv's fixup phase.
  propagatedBuildInputs = targetDependencies;

  installPhase = ''
    runHook preInstall

    ${lib.concatMapStringsSep "\n" copyHeaderTree headerTrees}
    ${lib.concatMapStringsSep "\n" installGeneratedFile generatedFileEntries}
    ${lib.optionalString (targetDependencies != [ ]) ''
      mkdir -p "$out/nix-support"
      printf '%s\n' ${lib.escapeShellArgs targetDependencyPaths} \
        > "$out/nix-support/propagated-build-inputs"
    ''}

    runHook postInstall
  '';

  doInstallCheck = true;
  installCheckPhase = ''
    runHook preInstallCheck

    # Package checks are observational. Hash the complete output before and
    # after the hook so a caller cannot accidentally mutate files after the
    # common invariants have inspected them.
    snapshot_output() {
      find "$out" -type f -print0 \
        | sort -z \
        | xargs -0 -r sha256sum --zero
    }
    expected_snapshot="$NIX_BUILD_TOP/header-package-output.sha256"
    actual_snapshot="$NIX_BUILD_TOP/header-package-output-after-check.sha256"
    snapshot_output > "$expected_snapshot"
    runHook postInstallCheck
    snapshot_output > "$actual_snapshot"
    expected_digest="$(sha256sum "$expected_snapshot" | cut -d ' ' -f 1)"
    actual_digest="$(sha256sum "$actual_snapshot" | cut -d ' ' -f 1)"
    if test "$expected_digest" != "$actual_digest"; then
      echo "error: iOS header package check hook modified the output" >&2
      exit 1
    fi

    for relative_path in ${lib.escapeShellArgs requiredPaths}; do
      if ! test -e "$out/$relative_path"; then
        echo "error: required header-package output is missing: $relative_path" >&2
        exit 1
      fi
    done

    unexpected_artifact="$(find "$out" \( \
      -type f \( \
        -name '*.a' -o -name '*.o' -o -name '*.dylib' -o \
        -name '*.so' -o -name '*.so.*' \
      \) -o -type d -name '*.framework' \
    \) -print -quit)"
    if test -n "$unexpected_artifact"; then
      echo "error: pure header package contains a compiled artifact: $unexpected_artifact" >&2
      exit 1
    fi

    unexpected_output_entry="$(find "$out" \( \
      -type l -o \( ! -type d ! -type f \) \
    \) -print -quit)"
    if test -n "$unexpected_output_entry"; then
      echo "error: pure header package contains a symlink or special file: $unexpected_output_entry" >&2
      exit 1
    fi
  '';

  meta = {
    platforms = lib.platforms.all;
  }
  // meta;
}
