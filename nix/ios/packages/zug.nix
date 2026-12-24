{
  mkCMakePackageVersion,
  mkIOSHeaderPackage,
  packageSpec,
  zug,
}:

let
  zugConfig = ''
    get_filename_component(_ZUG_PREFIX "''${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
    if(NOT TARGET zug)
      add_library(zug INTERFACE IMPORTED)
      set_target_properties(zug PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "''${_ZUG_PREFIX}/include"
        INTERFACE_COMPILE_FEATURES cxx_std_14)
    endif()
    set(Zug_VERSION "${packageSpec.version}")
    unset(_ZUG_PREFIX)
  '';
  zugConfigVersion = mkCMakePackageVersion {
    compatibility = "SameMajorVersion";
    version = packageSpec.version;
  };
in
mkIOSHeaderPackage {
  pname = "zug-ios";
  inherit (packageSpec) version;
  src = zug.src;

  headerTrees = [
    {
      source = "zug";
      destination = "include/zug";
    }
  ];

  generatedFiles = {
    "lib/cmake/Zug/ZugConfig.cmake" = zugConfig;
    "lib/cmake/Zug/ZugConfigVersion.cmake" = zugConfigVersion;
  };

  requiredPaths = [
    "include/zug/transduce.hpp"
    "include/zug/transducer/filter.hpp"
    "include/zug/transducer/map.hpp"
    "lib/cmake/Zug/ZugConfig.cmake"
    "lib/cmake/Zug/ZugConfigVersion.cmake"
  ];

  meta = {
    description = "Pure Zug transducer headers for Krita";
    inherit (zug.meta) license;
  };
}
