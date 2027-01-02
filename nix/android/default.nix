{
  pkgs,
  source,
  # Overlays shared by every platform, such as the common Qt release.
  overlays ? [ ],
  androidAbi ? "arm64-v8a",
  packageName ? "librepaint-android",
}:

let
  inherit (pkgs) lib;

  androidHost = import pkgs.path {
    localSystem = pkgs.stdenv.hostPlatform;
    inherit overlays;
    config = {
      allowUnfree = true;
      android_sdk.accept_license = true;
    };
  };

  sdkComposition = androidHost.androidenv.composeAndroidPackages {
    buildToolsVersions = [ android.buildToolsVersion ];
    includeCmake = false;
    includeEmulator = false;
    includeNDK = true;
    includeSystemImages = false;
    ndkVersion = "27.3.13750724";
    platformVersions = [ android.compileSdk ];
  };

  # The SDK, the NDK and the target of one ABI, shared by every Android
  # expression. The NDK ships its tools for x86_64 Linux hosts.
  android = rec {
    abi = androidAbi;
    cpu =
      {
        "arm64-v8a" = "aarch64";
        "x86_64" = "x86_64";
      }
      .${androidAbi};
    triple = "${cpu}-linux-android";
    apiLevel = "28";
    compileSdk = "35";
    buildToolsVersion = "35.0.0";
    sdkRoot = "${sdkComposition.androidsdk}/libexec/android-sdk";
    ndkRoot = "${sdkRoot}/ndk-bundle";
    buildTools = "${sdkRoot}/build-tools/${buildToolsVersion}";
    toolBin = "${ndkRoot}/toolchains/llvm/prebuilt/linux-x86_64/bin";
    sysroot = "${ndkRoot}/toolchains/llvm/prebuilt/linux-x86_64/sysroot";
    platformLibDir = "${sysroot}/usr/lib/${triple}/${apiLevel}";
    clang = "${toolBin}/${triple}${apiLevel}-clang";
  };

  openssl = import ./openssl.nix {
    inherit android;
    pkgs = androidHost;
  };

  qtbase = import ./qtbase.nix {
    inherit android openssl;
    pkgs = androidHost;
  };

  qtPlatformPlugin = import ./qt-platform-plugin.nix { inherit android qtbase; };

  qtModule =
    arguments:
    import ./qt-module.nix (
      {
        inherit android qtbase;
        pkgs = androidHost;
      }
      // arguments
    );
  qtsvg = qtModule { moduleName = "qtsvg"; };
  qtshadertools = qtModule { moduleName = "qtshadertools"; };
  qtlanguageserver = qtModule { moduleName = "qtlanguageserver"; };
  qtdeclarative = qtModule {
    moduleName = "qtdeclarative";
    dependencies = [
      qtlanguageserver
      qtshadertools
      qtsvg
    ];
  };
  qt5compat = qtModule {
    moduleName = "qt5compat";
    dependencies = [
      qtdeclarative
      qtshadertools
    ];
  };
  qtimageformats = qtModule { moduleName = "qtimageformats"; };

  cross = import ./cross.nix {
    inherit android;
    pkgs = androidHost;
  };
  sourceDependencies = import ./dependencies.nix {
    inherit
      android
      cross
      kf6
      qt5compat
      qtbase
      ;
    dependencyRecipes = depsManagement;
    pkgs = androidHost;
  };
  sourceDependencyPrefix = androidHost.buildEnv {
    name = "librepaint-android-${androidAbi}-source-dependencies";
    paths = with sourceDependencies; [
      boost
      brotli
      eigen
      exiv2
      expat
      fftw
      fontconfig
      freetype
      fribidi
      giflib
      glib
      gsl
      harfbuzz
      imath
      immer
      json-c
      lager
      lcms2
      libaom
      libde265
      libdeflate
      libffi
      libheif
      libhwy
      libintl
      libjpeg-turbo
      libjxl
      libmypaint
      libpng
      libraw
      libtiff
      libunibreak
      libwebp
      minizip-ng
      opencolorio
      openexr
      openjpeg
      pcre2
      pystring
      sqlite
      x265
      xsimd
      yaml-cpp
      zlib
      zug
    ];
    pathsToLink = [
      "/etc"
      "/include"
      "/lib"
      "/share"
    ];
  };
  kf6 = import ../cross/kf6.nix {
    inherit cross qtbase qtdeclarative;
    inherit (sourceDependencies) libintl zlib;
    pkgs = androidHost;
    hostTooling = "${lib.getDev androidHost.kdePackages.kconfig}/lib/cmake";
    platformFlags = [ "-DKF_SKIP_PO_PROCESSING=OFF" ];
    extra.kguiaddons = import ./kguiaddons.nix {
      inherit android;
      pkgs = androidHost;
    };
  };
  kf6Prefix = androidHost.buildEnv {
    name = "librepaint-android-${androidAbi}-kf6";
    paths = builtins.attrValues kf6;
    # The image format plugins of KImageFormats, the ktranscript plugin and
    # the QML module of KI18n reach the APK through the plugins and qml trees.
    pathsToLink = [
      "/include"
      "/lib"
      "/metatypes"
      "/plugins"
      "/qml"
      "/share"
    ];
  };
  python = import ./python.nix {
    inherit
      android
      cross
      openssl
      qtbase
      ;
    inherit (sourceDependencies) libffi sqlite zlib;
    pkgs = androidHost;
  };
  applicationDependencyPrefix = androidHost.buildEnv {
    name = "librepaint-android-${androidAbi}-application-dependencies";
    paths = with sourceDependencies; [
      ffmpeg
      kseexpr
      libkdcraw
      mlt
      poppler
      python.pyqt6
      python.pyqt6Sip
      python.python
      sdl2
      unwindstack
    ];
    pathsToLink = [
      "/include"
      "/jar"
      "/lib"
      "/share"
    ];
  };
  dependencyPrefix = androidHost.buildEnv {
    name = "librepaint-android-${androidAbi}-qt6-dependencies";
    paths = [
      qtbase
      qtsvg
      qtshadertools
      qtlanguageserver
      qtdeclarative
      qt5compat
      qtimageformats
      sourceDependencyPrefix
      sourceDependencies.quazip
      kf6Prefix
      applicationDependencyPrefix
      (import ../qt-translations.nix { buildPkgs = androidHost; })
    ];
    pathsToLink = [
      "/etc"
      "/include"
      "/jar"
      "/lib"
      "/libexec"
      "/metatypes"
      "/mkspecs"
      "/modules"
      "/plugins"
      "/qml"
      "/share"
      "/src"
      "/translations"
    ];
    ignoreCollisions = true;
    # CMake resolves a directory that a find command searches and re-roots it
    # when its real path lies outside CMAKE_FIND_ROOT_PATH, so a header
    # directory that buildEnv links as a whole is not found. The prefix holds
    # real directories and links only files. cp gives the directories that
    # it creates the read-only mode of the store, and a directory link inside
    # them is replaced in a later pass.
    postBuild = ''
      while true; do
        mapfile -d "" directory_links < <(find "$out" -type l -xtype d -print0)
        (( ''${#directory_links[@]} )) || break
        for link in "''${directory_links[@]}"; do
          target="$(readlink -f "$link")"
          rm "$link"
          mkdir "$link"
          cp -rs "$target/." "$link/"
          chmod -R u+w "$link"
        done
      done
    '';
  };

  # The stock gradle_8 comes from the binary cache. Overriding its java would
  # rebuild the distribution locally. Every Gradle step below exports JAVA_HOME
  # for JDK 17, which replaces the default java of the wrapper.
  gradle = androidHost.gradle_8;
  gradleOptions = "--no-daemon --init-script ${pkgs.path}/pkgs/development/tools/build-managers/gradle/init-build.gradle -Pandroid.aapt2FromMavenOverride=${android.buildTools}/aapt2";
  gradleLockProject = androidHost.stdenvNoCC.mkDerivation {
    pname = "librepaint-android-gradle-lock";
    version = "1";
    src = ./gradle-lock;

    nativeBuildInputs = [
      androidHost.jdk17_headless
      gradle
    ];

    dontConfigure = true;

    preBuild = ''
      export ANDROID_HOME=${android.sdkRoot}
      export ANDROID_SDK_ROOT=${android.sdkRoot}
      export ANDROID_USER_HOME="$NIX_BUILD_TOP/android-home"
      export GRADLE_USER_HOME="$NIX_BUILD_TOP/gradle-home"
      export HOME="$NIX_BUILD_TOP/home"
      export JAVA_HOME=${androidHost.jdk17_headless.home}
      mkdir -p "$ANDROID_USER_HOME" "$GRADLE_USER_HOME" "$HOME"

      if [[ -n "''${MITM_CACHE_HOST-}" ]]; then
        gradleTrustStore="$NIX_BUILD_TOP/gradle-mitm-keystore"
        gradleTrustStorePassword=librepaint
        ${androidHost.jdk17_headless}/bin/keytool -importcert -noprompt \
          -file "$MITM_CACHE_CA" -alias librepaint \
          -keystore "$gradleTrustStore" \
          -storepass "$gradleTrustStorePassword" >/dev/null
        export GRADLE_OPTS="''${GRADLE_OPTS-} -Dhttp.proxyHost=$MITM_CACHE_HOST -Dhttp.proxyPort=$MITM_CACHE_PORT -Dhttps.proxyHost=$MITM_CACHE_HOST -Dhttps.proxyPort=$MITM_CACHE_PORT -Djavax.net.ssl.trustStore=$gradleTrustStore -Djavax.net.ssl.trustStorePassword=$gradleTrustStorePassword"
      fi
    '';

    gradleUpdateScript = ''
      runHook preBuild
      gradle ${gradleOptions} assembleRelease
    '';

    buildPhase = ''
      runHook preBuild
      gradle ${gradleOptions} assembleRelease
      runHook postBuild
    '';

    installPhase = ''
      runHook preInstall
      lockApk="$(find build/outputs/apk/release -type f \
        -name '*-release-unsigned.apk' -print -quit)"
      install -Dm644 "$lockApk" "$out/gradle-lock.apk"
      runHook postInstall
    '';
  };
  androidGradleCache = gradle.fetchDeps {
    pkg = gradleLockProject;
    data = ./gradle-deps.json;
  };
  # packaging/android/apk/gradlew runs this in the Gradle project directory.
  gradleWrapper = androidHost.writeShellScript "librepaint-android-gradle" ''
    exec ${gradle}/bin/gradle ${gradleOptions} "$@"
  '';
  androidTestGradleWrapper = androidHost.writeShellScript "librepaint-android-test-gradle" ''
    set -euo pipefail

    cacheState="$(mktemp -d)"
    cachePid=""
    cleanup() {
      if [[ -n "$cachePid" ]]; then
        kill "$cachePid" 2>/dev/null || true
        wait "$cachePid" 2>/dev/null || true
      fi
      rm -rf -- "$cacheState"
    }
    trap cleanup EXIT

    ${androidHost.openssl}/bin/openssl genrsa -out "$cacheState/ca.key" 2048 >/dev/null 2>&1
    ${androidHost.openssl}/bin/openssl req -x509 -new -nodes \
      -key "$cacheState/ca.key" -sha256 -days 1 \
      -out "$cacheState/ca.cer" \
      -subj "/C=JP/ST=local/L=local/O=LibrePaint/OU=Android/CN=localhost"
    cacheHost=127.0.0.1
    cachePort="$(${androidHost.python3Packages.ephemeral-port-reserve}/bin/ephemeral-port-reserve "$cacheHost")"
    ${androidHost.mitm-cache}/bin/mitm-cache \
      -k "$cacheState/ca.key" -c "$cacheState/ca.cer" \
      -l"$cacheHost:$cachePort" replay ${androidGradleCache} \
      >"$cacheState/mitm-cache.log" 2>&1 &
    cachePid=$!
    cacheReady=0
    for _attempt in $(seq 1 50); do
      if ${androidHost.curl}/bin/curl --silent --output /dev/null \
          "http://$cacheHost:$cachePort"; then
        cacheReady=1
        break
      fi
      if ! kill -0 "$cachePid" 2>/dev/null; then
        cat "$cacheState/mitm-cache.log" >&2
        exit 1
      fi
      sleep 0.1
    done
    if [[ "$cacheReady" != 1 ]]; then
      cat "$cacheState/mitm-cache.log" >&2
      exit 1
    fi

    keyStore="$cacheState/keystore"
    keyStorePassword=librepaint
    ${androidHost.jdk17_headless}/bin/keytool -importcert -noprompt \
      -file "$cacheState/ca.cer" -alias librepaint \
      -keystore "$keyStore" -storepass "$keyStorePassword" >/dev/null

    execStatus=0
    ${gradle}/bin/gradle ${gradleOptions} \
      -Dhttp.proxyHost="$cacheHost" -Dhttp.proxyPort="$cachePort" \
      -Dhttps.proxyHost="$cacheHost" -Dhttps.proxyPort="$cachePort" \
      -Djavax.net.ssl.trustStore="$keyStore" \
      -Djavax.net.ssl.trustStorePassword="$keyStorePassword" \
      "$@" || execStatus=$?
    exit "$execStatus"
  '';

  depsManagement = androidHost.fetchFromGitLab {
    domain = "invent.kde.org";
    owner = "packaging";
    repo = "krita-deps-management";
    rev = "0fd95c4efca2e5b5024121bb0ccae5b353956cd9";
    hash = "sha256-HdV3KRydtw94mtVn1ZXGmKPH5Qro33UZEj3KtPc1lj8=";
  };

  gmicQtSource = import ../cross/gmic-qt-source.nix { pkgs = androidHost; };

  nativeBuild = pkgs.stdenv.mkDerivation {
    pname = "${packageName}-native";
    version = import ../version.nix;
    src = source;

    strictDeps = true;
    dontPatchELF = true;
    dontStrip = true;

    nativeBuildInputs = [
      androidHost.cmake
      androidHost.gettext
      androidHost.gawk
      androidHost.jdk17_headless
      androidHost.ninja
      androidHost.pkg-config
      androidHost.unzip
      python.hostPython
    ];

    cmakeGenerator = "Ninja";
    cmakeBuildDir = "build";
    cmakeBuildType = "Release";
    cmakeFlags = [
      "-DLIBREPAINT_CHANNEL:STRING=release"
      "-DBUILD_KRITA_QT_DESIGNER_PLUGINS:BOOL=OFF"
      "-DBUILD_TESTING:BOOL=OFF"
      "-DBUILD_WITH_QT6:BOOL=ON"
      "-DCMAKE_BUILD_TYPE:STRING=Release"
      "-DCMAKE_INSTALL_BINDIR:PATH=bin"
      "-DCMAKE_INSTALL_DOCDIR:PATH=share/doc/krita"
      "-DCMAKE_INSTALL_INCLUDEDIR:PATH=include"
      "-DCMAKE_INSTALL_INFODIR:PATH=share/info"
      "-DCMAKE_INSTALL_LIBDIR:PATH=lib"
      "-DCMAKE_INSTALL_LIBEXECDIR:PATH=libexec"
      "-DCMAKE_INSTALL_LOCALEDIR:PATH=share/locale"
      "-DCMAKE_INSTALL_MANDIR:PATH=share/man"
      "-DCMAKE_INSTALL_SBINDIR:PATH=sbin"
      "-DCMAKE_AR:FILEPATH=${android.toolBin}/llvm-ar"
      "-DCMAKE_FIND_ROOT_PATH:PATH=${dependencyPrefix}"
      "-DCMAKE_PREFIX_PATH:PATH=${dependencyPrefix}"
      "-DCMAKE_RANLIB:FILEPATH=${android.toolBin}/llvm-ranlib"
      "-DCMAKE_STRIP:FILEPATH=${android.toolBin}/llvm-strip"
      "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${qtbase}/lib/cmake/Qt6/qt.toolchain.cmake"
      "-DECM_DIR:PATH=${androidHost.kdePackages.extra-cmake-modules}/share/ECM/cmake"
      "-DEGL_INCLUDE_DIR:PATH=${android.sysroot}/usr/include"
      "-DEGL_LIBRARY:FILEPATH=${android.platformLibDir}/libEGL.so"
      "-DGETTEXT_MSGFMT_EXECUTABLE:FILEPATH=${androidHost.gettext}/bin/msgfmt"
      "-DGLESv2_INCLUDE_DIR:PATH=${android.sysroot}/usr/include"
      "-DGLESv2_LIBRARY:FILEPATH=${android.platformLibDir}/libGLESv2.so"
      "-DHIDE_SAFE_ASSERTS:BOOL=ON"
      "-DKF6_HOST_TOOLING:PATH=${lib.getDev androidHost.kdePackages.kconfig}/lib/cmake"
      "-DKRITA_REQUIRE_DISTRIBUTION_FEATURES:BOOL=ON"
      # The desktop packages bundle the Breeze color schemes.
      "-DFOUNDATION_BUILD:BOOL=ON"
      "-DLIBREPAINT_GMIC_SOURCE_DIR:PATH=${gmicQtSource}"
      "-DQT_ADDITIONAL_PACKAGES_PREFIX_PATH:PATH=${dependencyPrefix}"
      "-DQT_HOST_PATH:PATH=${qtbase.hostQt}"
      "-DQT_NO_GLOBAL_APK_TARGET_PART_OF_ALL:BOOL=ON"
      # The binding generators run with the interpreter of the build machine,
      # and the krita module compiles against the target interpreter.
      "-DPython_EXECUTABLE:FILEPATH=${python.hostPython}/bin/python3"
      "-DPython_INCLUDE_DIR:PATH=${python.python}/include/python${lib.versions.majorMinor python.python.version}"
      "-DPython_LIBRARY:FILEPATH=${python.python}/lib/libpython${lib.versions.majorMinor python.python.version}.so"
    ];

    preConfigure = ''
      export KRITA_INSTALL_PREFIX="$out"

      export ANDROID_ABI=${androidAbi}
      export ANDROID_HOME=${android.sdkRoot}
      export ANDROID_NDK_HOME=${android.ndkRoot}
      export ANDROID_NDK_ROOT=${android.ndkRoot}
      export ANDROID_SDK_ROOT=${android.sdkRoot}
      export ANDROID_USER_HOME="$NIX_BUILD_TOP/android-home"
      export GRADLE_USER_HOME="$NIX_BUILD_TOP/gradle-home"
      export HOME="$NIX_BUILD_TOP/home"
      export JAVA_HOME=${androidHost.jdk17_headless.home}
      export KDECI_ANDROID_ABI=${androidAbi}
      export KDECI_ANDROID_NDK_ROOT=${android.ndkRoot}
      export KDECI_ANDROID_SDK_ROOT=${android.sdkRoot}
      export KRITA_UNSTABLE_PACKAGE_SUFFIX=""
      export QT_ADDITIONAL_HOST_PACKAGES_PREFIX_PATH='${qtdeclarative.hostQtModule};${qtlanguageserver.hostQtModule};${qtshadertools.hostQtModule};${qtsvg.hostQtModule}'
      export PATH="${qtbase.hostQt}/bin:$PATH"
      mkdir -p "$ANDROID_USER_HOME" "$GRADLE_USER_HOME" "$HOME"

      appendToVar cmakeFlags "-DCMAKE_INSTALL_PREFIX:PATH=$KRITA_INSTALL_PREFIX"
      appendToVar cmakeFlags "-DQT_ADDITIONAL_HOST_PACKAGES_PREFIX_PATH:PATH=$QT_ADDITIONAL_HOST_PACKAGES_PREFIX_PATH"
    '';

    meta.description = "LibrePaint Android native libraries built from source with Qt 6";
  };

  incrementalDiscardedHooks = [
    "preUnpack"
    "postUnpack"
    "prePatch"
    "postPatch"
    "preConfigure"
    "postConfigure"
    "preBuild"
    "postBuild"
    "preInstall"
    "postInstall"
    "preFixup"
    "postFixup"
    "preInstallCheck"
    "postInstallCheck"
  ];

  # The incremental tree builds with tests and the default development
  # channel; the Nix outputs are the release channel.
  incrementalCmakeFlags = map (
    flag: if flag == "-DBUILD_TESTING:BOOL=OFF" then "-DBUILD_TESTING:BOOL=ON" else flag
  ) (lib.filter (flag: flag != "-DLIBREPAINT_CHANNEL:STRING=release") nativeBuild.cmakeFlags);
  androidCmakeFlagsFile = androidHost.writeText "librepaint-android-cmake-flags" (
    lib.concatStringsSep "\n" incrementalCmakeFlags + "\n"
  );
  androidConfigIdentity = builtins.hashString "sha256" (
    builtins.toJSON {
      inherit androidAbi;
      androidNdkRoot = android.ndkRoot;
      androidSdkRoot = android.sdkRoot;
      dependencyPrefix = toString dependencyPrefix;
      cmakeFlags = incrementalCmakeFlags;
    }
  );

  # Keep the SDK, dependency prefix, native build tools, and CMake contract in
  # the Nix closure while source files remain in the persistent worktree build.
  incrementalEnv = nativeBuild.overrideAttrs (
    old:
    {
      pname = "${packageName}-incremental-env";
      version = "1";
      src = null;
      patches = [ ];
      nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [ androidHost.ccache ];
      dontUnpack = true;
      phases = [ "installPhase" ];
      installPhase = ''
        mkdir -p "$out"
      '';
      doInstallCheck = false;
    }
    // lib.genAttrs incrementalDiscardedHooks (_hook: "")
  );

  # The package audit and the helper it runs live outside the compilation
  # source, so editing them rebuilds the package and not the native libraries.
  # The audit locates its helper relative to its own path.
  packageAudit = lib.fileset.toSource {
    root = ../..;
    fileset = lib.fileset.unions [
      ../../scripts/platform/audit-android-package
      ../../scripts/platform/audit-android-cross-library-rtti.py
      (import ../package-contents-check.nix { inherit lib; } "android")
    ];
  };

  # packaging/android/package-product assembles the APK and AAB in this
  # package and in the incremental build. gradlew.bat is the Windows launcher
  # and has the attribute eol=crlf, so Nix reads different bytes for it from a
  # checked-out work tree and from a commit; the script leaves it out.
  androidPackageSource = lib.fileset.toSource {
    root = ../../packaging/android;
    fileset = lib.fileset.unions [
      (lib.fileset.difference ../../packaging/android/apk ../../packaging/android/apk/gradlew.bat)
      ../../packaging/android/package.cmake
      ../../packaging/android/package-product
    ];
  };

  # The CMake flags of the packaging project. They name no native build, so
  # the development shell exports them too.
  packageCmakeFlags = [
    "-DCMAKE_AR:FILEPATH=${android.toolBin}/llvm-ar"
    "-DCMAKE_RANLIB:FILEPATH=${android.toolBin}/llvm-ranlib"
    "-DCMAKE_STRIP:FILEPATH=${android.toolBin}/llvm-strip"
    "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${qtbase}/lib/cmake/Qt6/qt.toolchain.cmake"
    "-DEGL_INCLUDE_DIR:PATH=${android.sysroot}/usr/include"
    "-DEGL_LIBRARY:FILEPATH=${android.platformLibDir}/libEGL.so"
    "-DGLESv2_INCLUDE_DIR:PATH=${android.sysroot}/usr/include"
    "-DGLESv2_LIBRARY:FILEPATH=${android.platformLibDir}/libGLESv2.so"
    "-DQT_ADDITIONAL_PACKAGES_PREFIX_PATH:PATH=${dependencyPrefix}"
    "-DQT_HOST_PATH:PATH=${qtbase.hostQt}"
  ];
  packageCmakeFlagsFile = androidHost.writeText "${packageName}-package-cmake-flags" (
    lib.concatLines packageCmakeFlags
  );

  librepaint = pkgs.stdenv.mkDerivation {
    pname = packageName;
    version = import ../version.nix;
    src = androidPackageSource;

    strictDeps = true;
    dontPatchELF = true;
    dontStrip = true;

    nativeBuildInputs = [
      androidHost.cmake
      androidHost.gawk
      androidHost.jdk17_headless
      androidHost.ninja
      androidHost.python3
      androidHost.unzip
      gradle
    ];

    mitmCache = androidGradleCache;

    dontUseCmakeConfigure = true;

    # androiddeployqt starts apk/gradlew, which names its interpreter through
    # /usr/bin/env; the build sandbox has no /usr/bin/env.
    postPatch = ''
      patchShebangs --build apk/gradlew
    '';

    preConfigure = ''
      export ANDROID_ABI=${androidAbi}
      export ANDROID_HOME=${android.sdkRoot}
      export ANDROID_NDK_HOME=${android.ndkRoot}
      export ANDROID_NDK_ROOT=${android.ndkRoot}
      export ANDROID_SDK_ROOT=${android.sdkRoot}
      export ANDROID_USER_HOME="$NIX_BUILD_TOP/android-home"
      export GRADLE_USER_HOME="$NIX_BUILD_TOP/gradle-home"
      export HOME="$NIX_BUILD_TOP/home"
      export JAVA_HOME=${androidHost.jdk17_headless.home}
      export LIBREPAINT_ANDROID_GRADLE_WRAPPER=${gradleWrapper}
      export QT_ADDITIONAL_HOST_PACKAGES_PREFIX_PATH='${qtdeclarative.hostQtModule};${qtlanguageserver.hostQtModule};${qtshadertools.hostQtModule};${qtsvg.hostQtModule}'
      export PATH="${qtbase.hostQt}/bin:$PATH"
      mkdir -p "$ANDROID_USER_HOME" "$GRADLE_USER_HOME" "$HOME"
    '';

    preBuild = ''
      export GRADLE_OPTS="''${GRADLE_OPTS-} -Dhttp.proxyHost=$MITM_CACHE_HOST -Dhttp.proxyPort=$MITM_CACHE_PORT -Dhttps.proxyHost=$MITM_CACHE_HOST -Dhttps.proxyPort=$MITM_CACHE_PORT -Djavax.net.ssl.trustStore=$MITM_CACHE_KEYSTORE -Djavax.net.ssl.trustStorePassword=$MITM_CACHE_KS_PWD"
    '';

    buildPhase = ''
      runHook preBuild
      bash ./package-product \
        --abi ${androidAbi} \
        --native-prefix ${nativeBuild} \
        --dependency-prefix ${dependencyPrefix} \
        --runtime-prefix ${dependencyPrefix} \
        --runtime-prefix ${nativeBuild} \
        --runtime-prefix ${qtPlatformPlugin} \
        --cmake-flags-file ${packageCmakeFlagsFile} \
        --work-dir "$NIX_BUILD_TOP/package" \
        --output-dir "$out" \
        --channel release \
        --version "$version"
      runHook postBuild
    '';

    installPhase = ''
      runHook preInstall
      bash ${packageAudit}/scripts/platform/audit-android-package \
        "$out/LibrePaint-${androidAbi}.apk" \
        ${androidAbi} \
        ${android.toolBin}/llvm-readelf \
        product
      python3 ${packageAudit}/scripts/platform/check-package-contents.py package \
        --platform android \
        --abi ${androidAbi} \
        --package "$out/LibrePaint-${androidAbi}.apk" \
        --exclusions ${packageAudit}/packaging/android/package-exclusions.json \
        --install-prefix ${nativeBuild} \
        --qt-plugins ${dependencyPrefix}/plugins \
        --qt-plugins ${qtPlatformPlugin}/lib \
        --qmlimportscanner ${qtdeclarative.hostQtModule}/libexec/qmlimportscanner \
        --qml-import-path ${nativeBuild}/lib/qml \
        --qml-import-path ${dependencyPrefix}/qml
      python3 ${packageAudit}/scripts/platform/check-package-contents.py qt-plugins \
        --platform android \
        --abi ${androidAbi} \
        --exclusions ${packageAudit}/packaging/android/package-exclusions.json \
        --qt-plugins ${dependencyPrefix}/plugins \
        --qt-plugins ${qtPlatformPlugin}/lib \
        ${lib.concatMapStringsSep " " (module: "--desktop-qt-plugins ${module}/lib/qt-6/plugins") [
          pkgs.qt6.qtbase
          pkgs.qt6.qtdeclarative
          pkgs.qt6.qtimageformats
          pkgs.qt6.qtsvg
          (import ../kimageformats.nix { inherit (pkgs) lib kdePackages; })
        ]}
      runHook postInstall
    '';

    passthru.gradleDepsUpdate = androidGradleCache.updateScript;

    meta.description = "LibrePaint Android ${androidAbi} APK and AAB built from source with Qt 6";
  };

  librepaintUpdateBaseline = librepaint.overrideAttrs (old: {
    pname = "${packageName}-update-baseline";
    preConfigure = old.preConfigure + ''
      export ORG_GRADLE_PROJECT_librepaintUpdateBaseline=true
    '';
  });

  devShell = androidHost.mkShell {
    name = "${packageName}-development";
    inputsFrom = [ incrementalEnv ];
    packages = [
      androidHost.ccache
      androidHost.nixfmt
    ];
    shellHook = ''
      export LIBREPAINT_ANDROID_INCREMENTAL_SHELL=1
      export LIBREPAINT_ANDROID_CMAKE_FLAGS_FILE=${androidCmakeFlagsFile}
      export LIBREPAINT_ANDROID_PACKAGE_CMAKE_FLAGS_FILE=${packageCmakeFlagsFile}
      export LIBREPAINT_ANDROID_CONFIG_ID=${androidConfigIdentity}
      export LIBREPAINT_ANDROID_DEPENDENCY_PREFIX=${dependencyPrefix}
      export LIBREPAINT_ANDROID_GRADLE_WRAPPER=${androidTestGradleWrapper}
      export LIBREPAINT_ANDROID_PROFILE=${androidAbi}
      export LIBREPAINT_ANDROID_QT_PLATFORM_PLUGIN=${qtPlatformPlugin}
      export ANDROID_ABI=${androidAbi}
      export ANDROID_HOME=${android.sdkRoot}
      export ANDROID_NDK_HOME=${android.ndkRoot}
      export ANDROID_NDK_ROOT=${android.ndkRoot}
      export ANDROID_SDK_ROOT=${android.sdkRoot}
      export CMAKE_FIND_ROOT_PATH=${dependencyPrefix}
      export CMAKE_PREFIX_PATH=${dependencyPrefix}
      export JAVA_HOME=${androidHost.jdk17_headless.home}
      export QT_ADDITIONAL_HOST_PACKAGES_PREFIX_PATH='${qtdeclarative.hostQtModule};${qtlanguageserver.hostQtModule};${qtshadertools.hostQtModule};${qtsvg.hostQtModule}'
      export PATH=${android.sdkRoot}/platform-tools:${qtbase.hostQt}/bin:$PATH
      echo "LibrePaint Android Qt 6 environment (${androidAbi})"
      echo "  build: build-incremental ${
        if androidAbi == "arm64-v8a" then "android" else "android-${androidAbi}"
      } build"
    '';
  };
in
{
  androidDependencies = dependencyPrefix;
  inherit
    devShell
    librepaint
    librepaintUpdateBaseline
    nativeBuild
    qt5compat
    qtbase
    qtdeclarative
    qtimageformats
    qtlanguageserver
    qtPlatformPlugin
    qtshadertools
    qtsvg
    ;
  inherit python;
  inherit (sourceDependencies)
    boost
    eigen
    exiv2
    expat
    fftw
    fontconfig
    freetype
    fribidi
    giflib
    glib
    gsl
    harfbuzz
    imath
    immer
    json-c
    lager
    lcms2
    libaom
    libde265
    libdeflate
    libffi
    libheif
    libhwy
    libintl
    libjpeg-turbo
    libjxl
    libkdcraw
    libmypaint
    libpng
    libraw
    libtiff
    libunibreak
    libwebp
    minizip-ng
    opencolorio
    openexr
    openjpeg
    pcre2
    poppler
    pystring
    quazip
    sqlite
    x265
    xsimd
    yaml-cpp
    zlib
    zug
    ;
}
