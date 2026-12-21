# Qt's Android platform plugin with the fixes LibrePaint needs. It replaces the
# plugin of qtbase when the APK is assembled, so a fix in the plugin rebuilds
# neither the Qt modules, the dependencies nor the application.
{ androidAbi, qtbase }:

let
  pluginFile = "libplugins_platforms_qtforandroid_${androidAbi}.so";
in
qtbase.overrideAttrs (old: {
  pname = "qt-android-platform-plugin-${androidAbi}";

  patches = (old.patches or [ ]) ++ [
    ./patches/qtbase-tablet-global-position.patch
    ./patches/qtbase-child-window-expose.patch
  ];

  buildPhase = ''
    runHook preBuild
    cmake --build . --parallel "$NIX_BUILD_CORES" --target QAndroidIntegrationPlugin
    runHook postBuild
  '';

  # The Gradle copyLibs task copies lib/ over the files of androiddeployqt.
  installPhase = ''
    runHook preInstall
    install -Dm 0755 "plugins/platforms/${pluginFile}" "$out/lib/${pluginFile}"
    runHook postInstall
  '';

  doInstallCheck = false;

  passthru = { inherit androidAbi pluginFile; };

  meta = old.meta // {
    description = "Qt ${qtbase.version} platform plugin for Android ${androidAbi} with LibrePaint's fixes";
  };
})
