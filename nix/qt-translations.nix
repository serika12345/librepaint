# The translation catalogs of Qt are platform-independent, so the package of
# every platform takes them from the qttranslations of the build machine.
# Only the data directory enters a target closure, so no setup hook of the
# host Qt reaches a target build.
{ buildPkgs }:

buildPkgs.runCommand "qttranslations-data" { } ''
  mkdir -p "$out"
  cp -a ${buildPkgs.qt6Packages.qttranslations}/translations "$out/translations"
''
