{
  immer,
  mkCMakePackageVersion,
  mkIOSHeaderPackage,
  packageSpec,
}:

let
  immerConfig = ''
    get_filename_component(_IMMER_PREFIX "''${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
    if(NOT TARGET immer)
      add_library(immer INTERFACE IMPORTED)
      set_target_properties(immer PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "''${_IMMER_PREFIX}/include"
        INTERFACE_COMPILE_FEATURES cxx_std_14)
    endif()
    set(Immer_VERSION "${packageSpec.version}")
    unset(_IMMER_PREFIX)
  '';
  immerConfigVersion = mkCMakePackageVersion {
    compatibility = "SameMajorVersion";
    version = packageSpec.version;
  };
in
mkIOSHeaderPackage {
  pname = "immer-ios";
  inherit (packageSpec) version;
  src = immer.src;

  headerTrees = [
    {
      source = "immer";
      destination = "include/immer";
    }
  ];

  generatedFiles = {
    "lib/cmake/Immer/ImmerConfig.cmake" = immerConfig;
    "lib/cmake/Immer/ImmerConfigVersion.cmake" = immerConfigVersion;
  };

  requiredPaths = [
    "include/immer/vector.hpp"
    "include/immer/vector_transient.hpp"
    "lib/cmake/Immer/ImmerConfig.cmake"
    "lib/cmake/Immer/ImmerConfigVersion.cmake"
  ];

  meta = {
    description = "Pure Immer immutable data structure headers for Krita";
    inherit (immer.meta) license;
  };
}
