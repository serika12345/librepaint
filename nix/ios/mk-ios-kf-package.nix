{
  findutils,
  frameworkDefaults,
  gettext,
  gnugrep,
  kfHostTooling,
  lib,
  mkIOSCMakePackage,
  python3,
  qtbase-ios,
  qtXcrunShim,
}:

{
  packageSpec,
  sourcePackage,
  targetPackageDependencies ? [ ],
  frameworkDependencies ? [ ],
  patches ? [ ],
  meta ? { },
}:

let
  inherit (packageSpec) artifact_contract configure_locks nix_dependencies;

  hostEcm = kfHostTooling.hostEcm;
  hostQt = kfHostTooling.hostQt;
  hostQtTools = kfHostTooling.hostQtTools;
  hostToolingPrefix = kfHostTooling.kf6HostTooling;

  cmakeBoolean = value: if value then "ON" else "OFF";

  nativeToolRoots = {
    ecm = hostEcm;
    gettext = gettext;
    kconfig = hostToolingPrefix;
    python3 = python3;
    qtbase = hostQt;
    qttools = hostQtTools;
  };
  nativeToolNames = nix_dependencies.native_tools;
  usesKConfigHostTooling = builtins.elem "kconfig" nativeToolNames;
  selectedNativeTools = map (name: nativeToolRoots.${name}) nativeToolNames;
  explicitPathNativeToolNames = [
    "ecm"
    "kconfig"
    "qtbase"
    "qttools"
  ];
  selectedExplicitPathNativeToolNames = builtins.filter (
    name: builtins.elem name explicitPathNativeToolNames
  ) nativeToolNames;
  selectedNativeSetupToolNames = builtins.filter (
    name: !builtins.elem name explicitPathNativeToolNames
  ) nativeToolNames;
  selectedNativeSetupTools = map (name: nativeToolRoots.${name}) selectedNativeSetupToolNames;

  commonCacheStringLocks = frameworkDefaults.cache_string_locks;
  moduleCacheStringLocks = configure_locks.cache_string_locks or { };
  cacheStringLocks = commonCacheStringLocks // moduleCacheStringLocks;
  commonCacheBooleanLocks = frameworkDefaults.cache_boolean_locks;
  moduleCacheBooleanLocks = configure_locks.cache_boolean_locks or { };
  cacheBooleanLocks = commonCacheBooleanLocks // moduleCacheBooleanLocks;

  builderOwnedCacheStrings = [
    "CMAKE_BUILD_TYPE"
    "CMAKE_OSX_ARCHITECTURES"
    "CMAKE_OSX_DEPLOYMENT_TARGET"
    "CMAKE_OSX_SYSROOT"
    "CMAKE_SYSTEM_NAME"
  ];
  projectCacheStringLocks = removeAttrs cacheStringLocks builderOwnedCacheStrings;
  cacheStringFlags = lib.mapAttrsToList (
    name: value: "-D${name}:STRING=${value}"
  ) projectCacheStringLocks;
  cacheBooleanFlags = lib.mapAttrsToList (
    name: value: "-D${name}:BOOL=${cmakeBoolean value}"
  ) cacheBooleanLocks;

  requiredQtComponents = configure_locks.required_qt_components;
  optionalQtComponents = configure_locks.optional_qt_components or [ ];
  allQtComponents = lib.unique (requiredQtComponents ++ optionalQtComponents);
  qtComponentFlags = map (
    component: "-DQt6${component}_DIR:PATH=${qtbase-ios}/lib/cmake/Qt6${component}"
  ) allQtComponents;

  staticArchives = artifact_contract.static_archives;
  standaloneObjects = artifact_contract.standalone_objects;
  requiredPaths = lib.unique (
    (packageSpec.required_paths or [ ])
    ++ (artifact_contract.required_paths or [ ])
    ++ (artifact_contract.required_interface_sources or [ ])
    ++ (artifact_contract.required_build_macros or [ ])
    ++ staticArchives
    ++ standaloneObjects
  );
  forbiddenPaths = lib.unique (
    frameworkDefaults.forbidden.paths ++ (artifact_contract.forbidden_paths or [ ])
  );

  sourceArchive = toString sourcePackage.src;

  allTargetDependencies = [ qtbase-ios ] ++ targetPackageDependencies ++ frameworkDependencies;
  dependencyEntry = dependency: {
    key = dependency.outPath;
    value = dependency;
  };
  allowedTargetDependencyClosure = map (entry: entry.value) (
    builtins.genericClosure {
      startSet = map dependencyEntry allTargetDependencies;
      operator = entry: map dependencyEntry (entry.value.propagatedBuildInputs or [ ]);
    }
  );
  allowedTargetStorePaths = map toString allowedTargetDependencyClosure;

  nativeReferencePaths = lib.unique (
    [
      sourceArchive
      (toString qtXcrunShim)
    ]
    ++ lib.optional usesKConfigHostTooling (toString kfHostTooling.kconfigCompiler)
    ++ map toString selectedNativeTools
  );
  forbiddenLiteralPaths = lib.unique (
    frameworkDefaults.forbidden.reference_literals ++ nativeReferencePaths
  );
  forbiddenLiteralCheckScript = lib.concatMapStrings (literal: ''
    if grep -R -a -l -F ${lib.escapeShellArg literal} "$out"; then
      echo "error: ${packageSpec.name} output contains forbidden reference: ${literal}" >&2
      exit 1
    fi
  '') forbiddenLiteralPaths;
  forbiddenPatternCheckScript = lib.concatMapStrings (pattern: ''
    if grep -R -a -l -E ${lib.escapeShellArg pattern} "$out"; then
      echo "error: ${packageSpec.name} output matches forbidden reference pattern: ${pattern}" >&2
      exit 1
    fi
  '') frameworkDefaults.forbidden.reference_patterns;

  isKI18n = packageSpec.name == "ki18n";
  ki18nPostInstallCheck = lib.optionalString isKI18n ''
    ki18n_macros="$out/lib/cmake/KF6I18n/KF6I18nMacros.cmake"
    if test "$(grep -Fxc '    set(KI18N_PYTHON_EXECUTABLE "python3")' "$ki18n_macros" || true)" -ne 1; then
      echo "error: installed KI18n fallback must remain the portable command python3" >&2
      exit 1
    fi
  '';
in
assert lib.assertMsg (
  !(packageSpec.host_only or false)
) "mkIOSKFPackage cannot build the host-only ECM manifest entry";
assert lib.assertMsg (
  lib.isAttrs sourcePackage
  && sourcePackage ? src
  && sourcePackage ? version
  && sourcePackage ? meta
  && sourcePackage.meta ? license
) "KF6 sourcePackage must expose the audited src/version/license contract";
assert lib.assertMsg (lib.all lib.isString requiredQtComponents)
  "KF6 ${packageSpec.name} required Qt components must be strings";
assert lib.assertMsg (lib.all lib.isString optionalQtComponents)
  "KF6 ${packageSpec.name} optional Qt components must be strings";
assert lib.assertMsg (
  lib.intersectLists requiredQtComponents optionalQtComponents == [ ]
) "KF6 ${packageSpec.name} Qt component cannot be both required and optional";
mkIOSCMakePackage {
  pname = "${packageSpec.name}-ios";
  inherit (packageSpec) version;
  src = sourcePackage.src;
  inherit patches;

  targetDependencies = allTargetDependencies;

  appleSdkResolver = qtXcrunShim;
  cmakeToolchainFile = "${qtbase-ios}/lib/cmake/Qt6/qt.toolchain.cmake";
  enableFullAppleToolchain = true;
  inspectAllAppleObjects = true;
  tryCompileTargetType = "STATIC_LIBRARY";

  nativeBuildInputs = lib.unique (
    [
      findutils
      gnugrep
    ]
    # Qt host tools are selected only through the absolute CMake paths below.
    # Their setup hooks would add macOS Qt and its closure to target searches.
    ++ selectedNativeSetupTools
  );

  cmakeFlags = [
    "-DCMAKE_FIND_PACKAGE_PREFER_CONFIG:BOOL=ON"
    "-DCMAKE_FIND_PACKAGE_TARGETS_GLOBAL:BOOL=ON"
    "-DCMAKE_FIND_USE_PACKAGE_REGISTRY:BOOL=OFF"
    "-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY:BOOL=OFF"
    "-DCMAKE_IGNORE_PREFIX_PATH:STRING=/opt/homebrew;/usr/local"
    "-DECM_DIR:PATH=${hostEcm}/share/ECM/cmake"
    "-DQT_APPLE_SDK:STRING=${frameworkDefaults.sdk_lock.name}"
    "-DQT_HOST_PATH:PATH=${hostQt}"
    "-DQT_HOST_PATH_CMAKE_DIR:PATH=${hostQt}/lib/cmake"
    "-DQT_XCRUN:FILEPATH=${qtXcrunShim}/bin/xcrun"
    "-DQt6_DIR:PATH=${qtbase-ios}/lib/cmake/Qt6"
    "-DQt6HostInfo_DIR:PATH=${hostQt}/lib/cmake/Qt6HostInfo"
    "-DQt6CoreTools_DIR:PATH=${hostQt}/lib/cmake/Qt6CoreTools"
    "-DQt6GuiTools_DIR:PATH=${hostQt}/lib/cmake/Qt6GuiTools"
    "-DQt6WidgetsTools_DIR:PATH=${hostQt}/lib/cmake/Qt6WidgetsTools"
  ]
  ++ lib.optional usesKConfigHostTooling "-DKF6_HOST_TOOLING:PATH=${hostToolingPrefix}"
  ++ lib.optional (builtins.elem "qttools" nativeToolNames) "-DQt6LinguistTools_DIR:PATH=${hostQtTools}/lib/cmake/Qt6LinguistTools"
  ++ qtComponentFlags
  ++ cacheStringFlags
  ++ cacheBooleanFlags;

  inherit requiredPaths;
  staticArchives = [ ];

  postConfigure = ''
    if sed '/^CMAKE_IGNORE_PREFIX_PATH:/d' CMakeCache.txt \
      | grep -E '(^|[=;])(/usr/local|/opt/homebrew)(;|$)'; then
      echo "error: ${packageSpec.name} configure cache contains a host package prefix" >&2
      exit 1
    fi
  '';

  postInstallCheck = ''
    for relative_path in ${lib.escapeShellArgs forbiddenPaths}; do
      if test -e "$out/$relative_path" || test -L "$out/$relative_path"; then
        echo "error: ${packageSpec.name} output contains forbidden path: $relative_path" >&2
        exit 1
      fi
    done
    for forbidden_root in doc examples tests; do
      if test -e "$out/$forbidden_root" || test -L "$out/$forbidden_root"; then
        echo "error: ${packageSpec.name} output contains forbidden $forbidden_root data" >&2
        exit 1
      fi
    done
    forbidden_dynamic="$(find "$out" \( \
      \( -type d \( -name '*.app' -o -name '*.framework' \) \) -o \
      \( -type f \( -name '*.dylib' -o -name '*.so' -o -name '*.so.*' \) \) \
      \) -print -quit)"
    if test -n "$forbidden_dynamic"; then
      echo "error: ${packageSpec.name} static output contains a dynamic artifact: $forbidden_dynamic" >&2
      exit 1
    fi
    while IFS= read -r -d "" executable; do
      if file "$executable" | grep -Fq 'Mach-O'; then
        echo "error: ${packageSpec.name} output contains a Mach-O tool: $executable" >&2
        exit 1
      fi
    done < <(find "$out" -type f -perm -0100 -print0)
    if find "$out" -type l ! -path "$out/nix-support/*" -print -quit | grep -q .; then
      echo "error: ${packageSpec.name} output contains a symlink outside nix-support" >&2
      exit 1
    fi

    ${forbiddenLiteralCheckScript}
    ${forbiddenPatternCheckScript}

    ${ki18nPostInstallCheck}

    store_references="$NIX_BUILD_TOP/${packageSpec.name}-store-references"
    grep -R -a -h -o -E \
      '/nix/store/[0-9a-z]{32}-[^][:space:][:cntrl:]";:,)>}]+' \
      "$out" | LC_ALL=C sort -u > "$store_references" || true
    while IFS= read -r store_reference; do
      test -n "$store_reference" || continue
      reference_allowed=false
      case "$store_reference" in
        "$out" | "$out"/*) reference_allowed=true ;;
      esac
      if test "$reference_allowed" = false; then
        for target_store_path in ${lib.escapeShellArgs allowedTargetStorePaths}; do
          case "$store_reference" in
            "$target_store_path" | "$target_store_path"/*)
              reference_allowed=true
              break
              ;;
          esac
        done
      fi
      if test "$reference_allowed" = false; then
        echo "error: ${packageSpec.name} output contains a non-target Nix store reference: $store_reference" >&2
        exit 1
      fi
    done < "$store_references"
  '';

  passthru = {
    iosFrameworkSpec = packageSpec;
    iosFrameworkDependencies = frameworkDependencies;
    iosExplicitPathNativeToolNames = selectedExplicitPathNativeToolNames;
    iosNativeSetupToolNames = selectedNativeSetupToolNames;
    iosSourceArchiveName = packageSpec.source.archive_name;
    iosSourceArchiveSha256 = packageSpec.source.archive_sha256;
  };

  meta = {
    description = "Static ${packageSpec.name} from KDE Frameworks for Krita on iPadOS";
    inherit (sourcePackage.meta) license;
  }
  // meta;
}
