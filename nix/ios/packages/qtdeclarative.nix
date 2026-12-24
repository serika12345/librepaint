{
  lib,
  mkIOSCMakePackage,
  packageSpec,
  python3,
  qt6Packages,
  qtbase-ios,
  qtXcrunShim,
  zlib-ios,
}:

let
  inherit (qt6Packages) qtdeclarative qtshadertools;
  hostQt = qt6Packages.qtbase;

  featureFlags =
    value: features: map (feature: "-DFEATURE_${feature}=${value}") features;
in
assert lib.assertMsg (packageSpec.name == "qtdeclarative")
  "Qt package manifest entry must be qtdeclarative";
assert lib.assertMsg (lib.all (version: version == packageSpec.version) [
  qtdeclarative.version
  qtshadertools.version
  hostQt.version
]) "Qt Declarative sources and host tools must all use Qt ${packageSpec.version}";
mkIOSCMakePackage {
  pname = "qtdeclarative-ios";
  inherit (packageSpec) version;
  inherit (qtdeclarative) src;

  targetDependencies = [
    qtbase-ios
    zlib-ios
  ];

  appleSdkResolver = qtXcrunShim;
  cmakeToolchainFile = "${qtbase-ios}/lib/cmake/Qt6/qt.toolchain.cmake";
  enableFullAppleToolchain = true;
  inspectAllAppleObjects = true;
  tryCompileTargetType = null;
  nativeBuildInputs = [ python3 ];

  cmakeFlags = [
    "-DBUILD_SHARED_LIBS=OFF"
    "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=TRUE"
    "-DQT_APPLE_SDK=iphoneos"
    "-DQT_BUILD_EXAMPLES=OFF"
    "-DQT_BUILD_TESTS=OFF"
    "-DQT_BUILD_TOOLS_BY_DEFAULT=OFF"
    "-DQT_GENERATE_SBOM=OFF"
    # Qt Quick Test and the test helper archives build only with Qt Test; one
    # helper records its build directory.
    "-DCMAKE_DISABLE_FIND_PACKAGE_Qt6Test=TRUE"
    "-DQT_HOST_PATH:PATH=${hostQt}"
    "-DQT_HOST_PATH_CMAKE_DIR:PATH=${hostQt}/lib/cmake"
    "-DQT_QMAKE_TARGET_MKSPEC=macx-ios-clang"
    "-DQT_XCRUN:FILEPATH=${qtXcrunShim}/bin/xcrun"
    # The iOS Qt modules live in separate prefixes and are consumed
    # through CMake, so qmake's single-prefix .pri and .prl files are left out.
    "-DQT_NO_QMAKE_SUPPORT_FILES=ON"
    "-DPython_EXECUTABLE:FILEPATH=${python3}/bin/python3"
    # The shader, QML compiler and type registration tools run on the build
    # host. The target libraries need no Qt Shader Tools library.
    "-DQt6QmlTools_DIR:PATH=${qtdeclarative}/lib/cmake/Qt6QmlTools"
    "-DQt6QuickTools_DIR:PATH=${qtdeclarative}/lib/cmake/Qt6QuickTools"
    "-DQt6ShaderToolsTools_DIR:PATH=${qtshadertools}/lib/cmake/Qt6ShaderToolsTools"
  ]
  ++ featureFlags "ON" packageSpec.configure.feature_locks.enabled
  ++ featureFlags "OFF" packageSpec.configure.feature_locks.disabled;

  requiredPaths = packageSpec.artifacts.required_paths;

  postUnpack = ''
    actual_source_sha256="$(sha256sum ${qtdeclarative.src} | cut -d ' ' -f 1)"
    if test "$actual_source_sha256" != "${packageSpec.source.archive_sha256}"; then
      echo "error: Qt Declarative source hash is $actual_source_sha256; expected ${packageSpec.source.archive_sha256}" >&2
      exit 1
    fi
  '';

  postInstallCheck = ''
    if find "$out" -name '*.dylib' -print -quit | grep -q .; then
      echo "error: Qt Declarative output contains a shared library" >&2
      exit 1
    fi
    for path in ${lib.escapeShellArgs packageSpec.artifacts.forbidden.paths}; do
      if test -e "$out/$path"; then
        echo "error: Qt Declarative installed a disabled component: $path" >&2
        exit 1
      fi
    done
  '';

  meta = {
    description = "Static Qt Quick and QML libraries cross-compiled for the LibrePaint iPadOS target";
    inherit (qtdeclarative.meta) license;
  };
}
