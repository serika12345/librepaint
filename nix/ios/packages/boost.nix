{
  boost,
  mkIOSHeaderPackage,
  packageSpec,
}:

let
  boostConfig = ''
    get_filename_component(_BOOST_PREFIX "''${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
    set(Boost_FOUND TRUE)
    set(Boost_VERSION "${packageSpec.version}")
    set(Boost_VERSION_STRING "${packageSpec.version}")
    if(NOT TARGET Boost::headers)
      add_library(Boost::headers INTERFACE IMPORTED)
      set_target_properties(Boost::headers PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "''${_BOOST_PREFIX}/include")
    endif()
    if(NOT TARGET Boost::boost)
      add_library(Boost::boost INTERFACE IMPORTED)
      set_target_properties(Boost::boost PROPERTIES INTERFACE_LINK_LIBRARIES Boost::headers)
    endif()
    if(NOT TARGET Boost::disable_autolinking)
      add_library(Boost::disable_autolinking INTERFACE IMPORTED)
      set_target_properties(Boost::disable_autolinking PROPERTIES INTERFACE_COMPILE_DEFINITIONS BOOST_ALL_NO_LIB)
    endif()
    unset(_BOOST_PREFIX)
  '';
  boostConfigVersion = ''
    set(PACKAGE_VERSION "${packageSpec.version}")
    if(PACKAGE_FIND_VERSION VERSION_GREATER PACKAGE_VERSION)
      set(PACKAGE_VERSION_COMPATIBLE FALSE)
    else()
      set(PACKAGE_VERSION_COMPATIBLE TRUE)
      if(PACKAGE_FIND_VERSION VERSION_EQUAL PACKAGE_VERSION)
        set(PACKAGE_VERSION_EXACT TRUE)
      endif()
    endif()
  '';
in
mkIOSHeaderPackage {
  pname = "boost-ios";
  inherit (packageSpec) version;
  src = boost.src;

  headerTrees = [
    {
      source = "boost";
      destination = "include/boost";
    }
  ];

  generatedFiles = {
    "lib/cmake/Boost-${packageSpec.version}/BoostConfig.cmake" = boostConfig;
    "lib/cmake/Boost-${packageSpec.version}/BoostConfigVersion.cmake" = boostConfigVersion;
  };

  requiredPaths = [
    "include/boost/version.hpp"
    "include/boost/circular_buffer.hpp"
    "include/boost/mp11.hpp"
    "lib/cmake/Boost-${packageSpec.version}/BoostConfig.cmake"
    "lib/cmake/Boost-${packageSpec.version}/BoostConfigVersion.cmake"
  ];

  meta = {
    description = "Boost headers and relocatable CMake metadata for Krita's iPadOS build";
    inherit (boost.meta) license;
  };
}
