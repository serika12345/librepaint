# The Android part of KGuiAddons: its Java classes, which its own build
# assembles with Gradle and network access, are packed reproducibly into an
# AAR here.
{ android, pkgs }:

let
  java = "${pkgs.jdk17_headless}/bin";
in
{
  postPatch = ''
    substituteInPlace src/CMakeLists.txt \
      --replace-fail '    add_subdirectory(android)' '    # The AAR is assembled during installation.'
  '';
  postInstall = ''
    cd ../src/android
    aarRoot="$NIX_BUILD_TOP/kguiaddons-aar"
    mkdir -p "$aarRoot/classes" "$aarRoot/content" "$out/jar"
    ${java}/javac \
      -source 8 \
      -target 8 \
      -encoding UTF-8 \
      -classpath ${android.sdkRoot}/platforms/android-${android.compileSdk}/android.jar \
      -d "$aarRoot/classes" \
      org/kde/guiaddons/*.java
    ${java}/jar \
      --create \
      --file "$aarRoot/content/classes.jar" \
      --date=1980-01-01T00:00:02Z \
      -C "$aarRoot/classes" .
    cp AndroidManifest.xml "$aarRoot/content/AndroidManifest.xml"
    ${java}/jar \
      --create \
      --no-manifest \
      --file "$out/jar/KF6GuiAddons.aar" \
      --date=1980-01-01T00:00:02Z \
      -C "$aarRoot/content" .
    install -Dm644 \
      KF6GuiAddons-android-dependencies.xml \
      "$out/lib/KF6GuiAddons_${android.abi}-android-dependencies.xml"
  '';
}
