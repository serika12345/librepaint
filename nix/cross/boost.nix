# The Boost headers and a CMake package for them. LibrePaint and its
# dependencies use the header-only libraries alone.
{ cross, pkgs }:

let
  inherit (pkgs) lib;
  inherit (pkgs.boost) version;
  config = pkgs.writeText "BoostConfig.cmake" ''
    get_filename_component(_BOOST_PREFIX "''${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
    set(Boost_FOUND TRUE)
    set(Boost_VERSION "${version}")
    set(Boost_VERSION_STRING "${version}")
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
  '';
  configVersion = pkgs.writeText "BoostConfigVersion.cmake" ''
    set(PACKAGE_VERSION "${version}")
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
pkgs.stdenvNoCC.mkDerivation {
  pname = "boost-${cross.platform.suffix}";
  inherit version;
  inherit (pkgs.boost) src;
  # Android x86_64 long double is IEEE binary128, but Boost.Math's x86
  # fp_traits branch assumes the 80-bit format. Remove when upstream selects
  # by LDBL_MANT_DIG before the architecture.
  patches = lib.optional (
    cross.platform.cpu == "x86_64"
  ) ../android/patches/boost-math-x86_64-binary128-long-double.patch;
  dontConfigure = true;
  dontBuild = true;
  dontFixup = true;
  installPhase = ''
    mkdir -p "$out/include"
    cp -R boost "$out/include/boost"
    install -Dm444 ${config} "$out/lib/cmake/Boost-${version}/BoostConfig.cmake"
    install -Dm444 ${configVersion} "$out/lib/cmake/Boost-${version}/BoostConfigVersion.cmake"
  '';
  meta = { inherit (pkgs.boost.meta) license; };
}
