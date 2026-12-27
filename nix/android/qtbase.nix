{
  android,
  pkgs,
}:

let
  hostQt = pkgs.qt6.qtbase;
  qtbase = pkgs.qt6.qtbase;
in
pkgs.stdenv.mkDerivation {
  pname = "qtbase-android-${android.abi}";
  inherit (qtbase) version src;

  strictDeps = true;
  dontPatchELF = true;
  dontStrip = true;

  nativeBuildInputs = [
    pkgs.cmake
    pkgs.jdk17_headless
    pkgs.ninja
    pkgs.perl
    pkgs.pkg-config
    pkgs.python3
  ];

  # Qt 6.12 builds a JAR with Gradle when its directory holds build.gradle,
  # settings.gradle and gradle/libs.versions.toml, and Gradle then needs
  # network access to resolve its plugins.  Without the version catalog Qt
  # falls back to javac, as Qt 6.11 did.  Remove this when the Android build
  # supplies an offline Gradle cache for Qt.
  postPatch = ''
    find . -path '*/android/jar/gradle/libs.versions.toml' -delete
    # CMake's add_jar passes its own -classpath after Qt's compile flags,
    # which drops android.jar from the fallback; add it to INCLUDE_JARS.
    substituteInPlace cmake/QtJavaHelpers.cmake \
      --replace-fail 'INCLUDE_JARS ''${arg_INCLUDE_JARS}' 'INCLUDE_JARS ''${arg_INCLUDE_JARS} ''${QT_ANDROID_JAR}'
  '';

  configurePhase = ''
    runHook preConfigure

    export ANDROID_HOME=${android.sdkRoot}
    export ANDROID_NDK_HOME=${android.ndkRoot}
    export ANDROID_NDK_ROOT=${android.ndkRoot}
    export ANDROID_SDK_ROOT=${android.sdkRoot}
    export JAVA_HOME=${pkgs.jdk17_headless.home}

    mkdir build
    cd build
    ../configure \
      -prefix "$out" \
      -qt-host-path ${hostQt} \
      -android-abis ${android.abi} \
      -android-sdk ${android.sdkRoot} \
      -android-ndk ${android.ndkRoot} \
      -android-javac-source 8 \
      -android-javac-target 8 \
      -opensource \
      -confirm-license \
      -release \
      -shared \
      -opengl es2 \
      -nomake examples \
      -nomake tests \
      -- \
      -DANDROID_PLATFORM=android-${android.apiLevel} \
      -DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,max-page-size=16384 \
      -DEGL_INCLUDE_DIR=${android.sysroot}/usr/include \
      -DEGL_LIBRARY=${android.platformLibDir}/libEGL.so \
      -DGLESv2_INCLUDE_DIR=${android.sysroot}/usr/include \
      -DGLESv2_LIBRARY=${android.platformLibDir}/libGLESv2.so \
      -DQT_BUILD_EXAMPLES=OFF \
      -DQT_BUILD_TESTS=OFF

    runHook postConfigure
  '';

  buildPhase = ''
    runHook preBuild
    cmake --build . --parallel "$NIX_BUILD_CORES"
    runHook postBuild
  '';

  installPhase = ''
    runHook preInstall
    cmake --install .
    runHook postInstall
  '';

  doInstallCheck = true;
  installCheckPhase = ''
    runHook preInstallCheck

    test -x "$out/bin/qt-cmake"
    test -f "$out/lib/cmake/Qt6/qt.toolchain.cmake"
    test -f "$out/src/android/templates/AndroidManifest.xml"
    test -f "$out/src/android/templates/res/values/libs.xml"
    test -f "$out/src/android/java/src/org/qtproject/qt/android/bindings/QtActivity.java"
    test -f "$out/lib/libQt6Core_${android.abi}.so"
    test -f "$out/lib/libQt6Gui_${android.abi}.so"
    test -f "$out/lib/libQt6Widgets_${android.abi}.so"
    test -f "$out/lib/libQt6Test_${android.abi}.so"
    test -f "$out/jar/Qt6Android.jar"

    grep -Fxq 'DEFAULT_ANDROID_ABIS = ${android.abi}' "$out/mkspecs/qdevice.pri"
    if grep -R -a -l -E 'org\.qtproject\.qt5|libQt5' "$out"; then
      echo "Qtbase Android output contains a Qt 5 reference" >&2
      exit 1
    fi

    runHook postInstallCheck
  '';

  passthru = { inherit hostQt; };

  meta = { inherit (qtbase.meta) license; };
}
