{
  boost-ios,
  lager,
  mkCMakePackageVersion,
  mkIOSHeaderPackage,
  packageSpec,
  zug-ios,
}:

let
  lagerConfig = ''
    include(CMakeFindDependencyMacro)
    find_dependency(Boost ${boost-ios.version} EXACT CONFIG)
    find_dependency(Zug ${zug-ios.version} EXACT CONFIG)

    get_filename_component(_LAGER_PREFIX "''${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
    if(NOT TARGET lager)
      add_library(lager INTERFACE IMPORTED)
      set_target_properties(lager PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "''${_LAGER_PREFIX}/include"
        INTERFACE_COMPILE_FEATURES cxx_std_17
        INTERFACE_LINK_LIBRARIES "Boost::boost;zug")
    endif()
    if(NOT TARGET lager::lager)
      add_library(lager::lager ALIAS lager)
    endif()
    set(Lager_VERSION "${packageSpec.version}")
    unset(_LAGER_PREFIX)
  '';
  lagerConfigVersion = mkCMakePackageVersion {
    compatibility = "SameMajorVersion";
    version = packageSpec.version;
  };
in
mkIOSHeaderPackage {
  pname = "lager-ios";
  inherit (packageSpec) version;
  src = lager.src;

  targetDependencies = [
    boost-ios
    zug-ios
  ];

  headerTrees = [
    {
      source = "lager";
      destination = "include/lager";
    }
  ];

  generatedFiles = {
    "lib/cmake/Lager/LagerConfig.cmake" = lagerConfig;
    "lib/cmake/Lager/LagerConfigVersion.cmake" = lagerConfigVersion;
  };

  requiredPaths = [
    "include/lager/extra/qt.hpp"
    "include/lager/state.hpp"
    "include/lager/store.hpp"
    "include/lager/watch.hpp"
    "lib/cmake/Lager/LagerConfig.cmake"
    "lib/cmake/Lager/LagerConfigVersion.cmake"
  ];

  meta = {
    description = "Pure Lager reactive state headers and core dependencies for Krita";
    inherit (lager.meta) license;
  };
}
