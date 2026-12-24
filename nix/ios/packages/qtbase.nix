{
  lib,
  freetype-ios,
  gnugrep,
  harfbuzz-ios,
  libpng-ios,
  mkIOSCMakePackage,
  packageSpec,
  qt6Packages,
  qtXcrunShim,
  toolchain,
  zlib-ios,
}:

let
  qtbase = qt6Packages.qtbase;
  hostQt = qt6Packages.qtbase;

  requiredPaths = packageSpec.artifacts.required_paths;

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
assert lib.assertMsg (
  lib.intersectLists packageSpec.configure.feature_locks.enabled packageSpec.configure.feature_locks.disabled
  == [ ]
) "Qtbase feature manifest enables and disables the same feature";
mkIOSCMakePackage {
  pname = "qtbase-ios";
  inherit (packageSpec) version;
  src = qtbase.src;
  patches = [
    ../patches/qtbase-accessibility-destroyed-objects.patch
    ../patches/qtbase-relocatable-source-tree.patch
    ../patches/qtbase-optional-qmake-support-files.patch
  ];

  targetDependencies = [
    zlib-ios
    libpng-ios
    freetype-ios
    harfbuzz-ios
  ];

  appleSdkResolver = qtXcrunShim;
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
        echo "error: Qtbase installed forbidden target output: $relative_path" >&2
        exit 1
      fi
    done
    for directory in doc examples sbom tests; do
      if test -e "$out/$directory" || test -L "$out/$directory"; then
        echo "error: Qtbase installed forbidden directory: $directory" >&2
        exit 1
      fi
    done
    forbidden_file="$(find "$out" \( \
      \( \( -type d -o -type l \) \( -name '*.app' -o -name '*.framework' \) \) -o \
      \( \( -type f -o -type l \) \
         \( -name '*.dylib' -o -name '*.so' -o -name '*.so.*' \) \) \
      \) -print -quit)"
    if test -n "$forbidden_file"; then
      echo "error: Qtbase installed a non-static target: $forbidden_file" >&2
      exit 1
    fi

    for executable_root in "$out/bin" "$out/libexec"; do
      test -d "$executable_root" || continue
      while IFS= read -r -d "" executable; do
        if file "$executable" | grep -Fq 'Mach-O'; then
          echo "error: Qtbase installed a target or host Mach-O tool: $executable" >&2
          exit 1
        fi
      done < <(find "$executable_root" -type f -perm -0100 -print0)
    done

    qmake_file="$(find "$out" \( -name '*.prl' -o -path "$out/mkspecs/modules/*.pri" \) -print -quit)"
    if test -n "$qmake_file"; then
      echo "error: Qtbase installed a qmake support file: $qmake_file" >&2
      exit 1
    fi
    if grep -R -a -l -F ${lib.escapeShellArg (toString qtbase.src)} "$out"; then
      echo "error: Qtbase output refers to its source archive" >&2
      exit 1
    fi

    for config in \
      "$out/bin/target_qt.conf" \
      "$out/mkspecs/qconfig.pri" \
      "$out/lib/cmake/Qt6/Qt6Dependencies.cmake"; do
      if grep -E -q '(^|[=;: ])(/usr/local|/opt/homebrew)([/;:]|$)' "$config"; then
        echo "error: Qtbase target configuration refers to an undeclared host prefix: $config" >&2
        exit 1
      fi
    done
  '';

  passthru = {
    iosQtModule = packageSpec.name;
  };

  meta = {
    description = "Static Qt ${packageSpec.version} base modules for the pinned Krita iPadOS target";
    inherit (qtbase.meta) license;
  };
}
