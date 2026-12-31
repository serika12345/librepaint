# The sources of scripts/platform/check-package-contents.py for one platform:
# the script, the exclusions of the platform, and the QML files that
# qmlimportscanner reads. Package derivations take them apart from the
# compilation source, so editing them rebuilds only the package.
{ lib }:
platform:
lib.fileset.unions [
  ../scripts/platform/check-package-contents.py
  (../packaging + "/${if platform == "ipados" then "ios" else platform}/package-exclusions.json")
  (lib.fileset.fileFilter (file: file.hasExt "qml" || file.hasExt "js") ../qmlmodules)
  (lib.fileset.fileFilter (file: file.hasExt "qml") ../plugins)
]
