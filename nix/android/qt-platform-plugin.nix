# Qt's Android platform plugin and its Java classes with the fixes LibrePaint
# needs. They replace the plugin and Qt6Android.jar of qtbase when the APK is
# assembled, so a fix in either rebuilds neither the Qt modules, the
# dependencies nor the application.
{ android, qtbase }:

let
  pluginFile = "libplugins_platforms_qtforandroid_${android.abi}.so";
in
qtbase.overrideAttrs (old: {
  pname = "qt-android-platform-plugin-${android.abi}";

  # The application cannot provide these fixes: the stylus position is mapped
  # and delivered inside the platform plugin, the Surface of a child window is
  # created and destroyed there, and QtWindow.java reports the focus window
  # before any event reaches the application.  Correcting them from the
  # application would repeat Qt's delivery of tablet, expose and focus events.
  patches = (old.patches or [ ]) ++ [
    ./patches/qtbase-tablet-global-position.patch
    ./patches/qtbase-child-window-expose.patch
    ./patches/qtbase-touch-focus-on-press.patch
  ];

  buildPhase = ''
    runHook preBuild
    cmake --build . --parallel "$NIX_BUILD_CORES" --target QAndroidIntegrationPlugin Qt6Android
    runHook postBuild
  '';

  # The Gradle copyLibs and copyAndroidRuntimeJars tasks copy lib/ and jar/
  # over the files of androiddeployqt.
  installPhase = ''
    runHook preInstall
    install -Dm 0755 "plugins/platforms/${pluginFile}" "$out/lib/${pluginFile}"
    install -Dm 0644 jar/Qt6Android.jar "$out/jar/Qt6Android.jar"
    runHook postInstall
  '';
})
