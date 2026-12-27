{
  android,
  dependencies ? [ ],
  moduleName,
  pkgs,
  qtbase,
  requiredLibraries ? [ ],
  requiredPaths ? [ ],
}:

let
  inherit (pkgs) lib;
  dependencyPrefixPath = lib.concatStringsSep ";" (map toString dependencies);
  hostModule = pkgs.qt6.${moduleName};
  hostDependencyModules = map (dependency: dependency.hostQtModule) dependencies;
  hostPrefixPath = lib.concatStringsSep ";" ([ hostModule ] ++ hostDependencyModules);
in
pkgs.stdenv.mkDerivation {
  pname = "${moduleName}-android-${android.abi}";
  inherit (hostModule) version src;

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

  # Same javac fallback as nix/android/qtbase.nix.
  postPatch = ''
    find . -path '*/android/jar/gradle/libs.versions.toml' -delete
  '';

  configurePhase = ''
    runHook preConfigure

    export ANDROID_HOME=${android.sdkRoot}
    export ANDROID_NDK_HOME=${android.ndkRoot}
    export ANDROID_NDK_ROOT=${android.ndkRoot}
    export ANDROID_SDK_ROOT=${android.sdkRoot}
    export JAVA_HOME=${pkgs.jdk17_headless.home}
    export LDFLAGS="''${LDFLAGS-} -Wl,-z,max-page-size=16384"
    export QT_ADDITIONAL_HOST_PACKAGES_PREFIX_PATH='${hostPrefixPath}'
    export QT_ADDITIONAL_PACKAGES_PREFIX_PATH='${dependencyPrefixPath}'

    mkdir build
    cd build
    moduleConfigure="$NIX_BUILD_TOP/qt-configure-module"
    cp ${qtbase}/bin/qt-configure-module "$moduleConfigure"
    chmod u+w "$moduleConfigure"
    substituteInPlace "$moduleConfigure" \
      --replace-fail 'script_dir_path=`dirname $0`' 'script_dir_path=${qtbase}/bin' \
      --replace-fail 'script_dir_path=`(cd "$script_dir_path"; pwd)`' ':' \
      --replace-fail \
        'cp "$script_dir_path/../lib/cmake/Qt6/qt-configure-module-flags.txt" "$opttmpfilepath"' \
        'cp "$script_dir_path/../lib/cmake/Qt6/qt-configure-module-flags.txt" "$opttmpfilepath"; chmod u+w "$opttmpfilepath"'
    "$moduleConfigure" .. -- \
      -DBUILD_TESTING=OFF \
      -DANDROID_PLATFORM=android-${android.apiLevel} \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX="$out" \
      -DCMAKE_SHARED_LINKER_FLAGS="-Wl,-z,max-page-size=16384" \
      -DEGL_INCLUDE_DIR=${android.sysroot}/usr/include \
      -DEGL_LIBRARY=${android.platformLibDir}/libEGL.so \
      -DGLESv2_INCLUDE_DIR=${android.sysroot}/usr/include \
      -DGLESv2_LIBRARY=${android.platformLibDir}/libGLESv2.so \
      "-DQT_ADDITIONAL_HOST_PACKAGES_PREFIX_PATH=${hostPrefixPath}" \
      "-DQT_ADDITIONAL_PACKAGES_PREFIX_PATH=${dependencyPrefixPath}" \
      -DQT_BUILD_EXAMPLES=OFF \
      -DQT_BUILD_STANDALONE_EXAMPLES=OFF \
      -DQT_BUILD_STANDALONE_TESTS=OFF \
      -DQT_BUILD_TESTS=OFF \
      -DQT_HOST_PATH=${qtbase.hostQt} \
      -DQT_INTERNAL_BUILD_STANDALONE_PARTS=OFF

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

    ${lib.concatMapStringsSep "\n" (library: ''
      test -f "$out/lib/libQt6${library}_${android.abi}.so"
    '') requiredLibraries}
    ${lib.concatMapStringsSep "\n" (path: ''
      test -e "$out/${path}"
    '') requiredPaths}
    if grep -R -a -l -E 'org\.qtproject\.qt5|libQt5' "$out"; then
      echo "${moduleName} Android output contains a Qt 5 reference" >&2
      exit 1
    fi

    runHook postInstallCheck
  '';

  propagatedBuildInputs = [ qtbase ] ++ dependencies;

  passthru.hostQtModule = hostModule;

  meta = { inherit (hostModule.meta) license; };
}
