# The source of the G'MIC plugin that the desktop packages build from
# nixpkgs' krita-plugin-gmic, with the compiled translations that the Makefiles
# of gmic-qt produce during that build. Android and iPadOS compile this source
# inside the application tree, see plugins/extensions/qmic/gmicqt.
{ pkgs }:

let
  plugin = pkgs.krita-plugin-gmic;
in
pkgs.runCommand "gmic-qt-source-${plugin.version}"
  {
    nativeBuildInputs = [
      pkgs.gnumake
      pkgs.qt6.qttools
    ];
  }
  ''
    cp -R ${plugin.src}/. "$out"
    chmod -R u+w "$out"
    cd "$out/gmic-qt"
    ${plugin.postPatch}
    make -C translations
    make -C translations/filters
    # rcc names a resource after its file, and the iPadOS executable also
    # holds the translations resource of LibrePaint.
    for qrc in gmic_qt translations wip_translations; do
      cp "$qrc.qrc" "gmicqt_$qrc.qrc"
    done
  ''
