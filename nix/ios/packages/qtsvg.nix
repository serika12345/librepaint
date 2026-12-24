{
  gnugrep,
  lib,
  mkIOSCMakePackage,
  packageSpec,
  qt6Packages,
  qtbase-ios,
  qtXcrunShim,
  toolchain,
  zlib-ios,
}:

let
  qtsvg = qt6Packages.qtsvg;
  hostQt = qt6Packages.qtbase;

  standaloneObjects = packageSpec.artifacts.standalone_objects;
  requiredPaths = packageSpec.artifacts.required_paths ++ standaloneObjects;

  cacheStringLocks = packageSpec.configure.cache_string_locks;
  cacheBooleanLocks = packageSpec.configure.cache_boolean_locks;
  commonCacheStringLocks = {
    CMAKE_BUILD_TYPE = "Release";
    CMAKE_OSX_ARCHITECTURES = toolchain.architecture;
    CMAKE_OSX_DEPLOYMENT_TARGET = toolchain.deploymentTarget;
    CMAKE_OSX_SYSROOT = "iphoneos";
    CMAKE_SYSTEM_NAME = "iOS";
  };
  qtCacheStringLocks = removeAttrs cacheStringLocks (builtins.attrNames commonCacheStringLocks);

  cmakeBoolean = value: if value then "ON" else "OFF";
  cacheBooleanFlags = lib.mapAttrsToList (name: value: "-D${name}=${cmakeBoolean value}") (
    removeAttrs cacheBooleanLocks [ "QT_WILL_BUILD_TOOLS" ]
  );
  qtCacheStringFlags = lib.mapAttrsToList (name: value: "-D${name}=${value}") qtCacheStringLocks;
  inputFlags = lib.mapAttrsToList (
    name: value: "-D${name}=${value}"
  ) packageSpec.configure.input_locks;
  enabledFeatureFlags = map (
    feature: "-DFEATURE_${feature}=ON"
  ) packageSpec.configure.feature_locks.enabled;
  disabledFeatureFlags = map (
    feature: "-DFEATURE_${feature}=OFF"
  ) packageSpec.configure.feature_locks.disabled;
in
mkIOSCMakePackage {
  pname = "qtsvg-ios";
  inherit (packageSpec) version;
  src = qtsvg.src;

  targetDependencies = [
    qtbase-ios
    zlib-ios
  ];

  appleSdkResolver = qtXcrunShim;
  cmakeToolchainFile = "${qtbase-ios}/lib/cmake/Qt6/qt.toolchain.cmake";
  enableFullAppleToolchain = true;
  inspectAllAppleObjects = true;
  tryCompileTargetType = null;
  nativeBuildInputs = [ gnugrep ];

  cmakeFlags = [
    "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG=TRUE"
    "-DQT_APPLE_SDK=iphoneos"
    "-DQT_HOST_PATH:PATH=${hostQt}"
    "-DQT_HOST_PATH_CMAKE_DIR:PATH=${hostQt}/lib/cmake"
    "-DQT_XCRUN:FILEPATH=${qtXcrunShim}/bin/xcrun"
    # The iOS Qt modules live in separate prefixes and are consumed
    # through CMake, so qmake's single-prefix .pri and .prl files are left out.
    "-DQT_NO_QMAKE_SUPPORT_FILES=ON"
  ]
  ++ qtCacheStringFlags
  ++ cacheBooleanFlags
  ++ inputFlags
  ++ enabledFeatureFlags
  ++ disabledFeatureFlags;

  inherit requiredPaths;
  staticArchives = [ ];

  postInstallCheck = ''
    for relative_path in ${lib.escapeShellArgs packageSpec.artifacts.forbidden.paths}; do
      if test -e "$out/$relative_path" || test -L "$out/$relative_path"; then
        echo "error: Qt SVG installed forbidden target output: $relative_path" >&2
        exit 1
      fi
    done
    for directory_name in doc docs examples sbom tests; do
      forbidden_directory="$(find "$out" \( -type d -o -type l \) -name "$directory_name" -print -quit)"
      if test -n "$forbidden_directory"; then
        echo "error: Qt SVG installed forbidden documentation or test data: $forbidden_directory" >&2
        exit 1
      fi
    done

    forbidden_file="$(find "$out" \( \
      \( \( -type d -o -type l \) \( -name '*.app' -o -name '*.framework' \) \) -o \
      \( \( -type f -o -type l \) \
         \( -name '*.dylib' -o -name '*.so' -o -name '*.so.*' \) \) \
      \) -print -quit)"
    if test -n "$forbidden_file"; then
      echo "error: Qt SVG installed a non-static target: $forbidden_file" >&2
      exit 1
    fi

    while IFS= read -r -d "" executable; do
      if file "$executable" | grep -Fq 'Mach-O'; then
        echo "error: Qt SVG installed a host or target Mach-O tool: $executable" >&2
        exit 1
      fi
    done < <(find "$out" -type f -perm -0100 -print0)

    if grep -R -a -l -F ${lib.escapeShellArg (toString qtsvg.src)} "$out"; then
      echo "error: Qt SVG output refers to its source archive" >&2
      exit 1
    fi
    for native_store_path in \
      ${lib.escapeShellArg (toString hostQt)} \
      ${lib.escapeShellArg (toString qtXcrunShim)}; do
      if grep -R -a -l -F "$native_store_path" "$out"; then
        echo "error: Qt SVG output refers to a native build input: $native_store_path" >&2
        exit 1
      fi
    done

    qmake_file="$(find "$out" \( -name '*.prl' -o -path "$out/mkspecs/modules/*.pri" \) -print -quit)"
    if test -n "$qmake_file"; then
      echo "error: Qt SVG installed a qmake support file: $qmake_file" >&2
      exit 1
    fi
  '';

  passthru = {
    iosQtModule = packageSpec.name;
    iosQtStandaloneObjects = standaloneObjects;
  };

  meta = {
    description = "Static Qt ${packageSpec.version} SVG modules for the pinned Krita iPadOS target";
    inherit (qtsvg.meta) license;
  };
}
