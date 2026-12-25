# Imported targets that find modules create for a static archive name only
# the archive, while the archive needs the libraries it was linked with. The
# private part of the library's pkg-config file records them.
#
# link_static_pkg_config_dependencies(<target> <pkg-config module>) attaches
# that private link set to <target> when the target resolves to a static
# archive. A target that resolves to a shared library keeps its link
# interface.

include_guard(GLOBAL)

find_package(PkgConfig QUIET)

function(link_static_pkg_config_dependencies target module)
    if(NOT TARGET "${target}")
        return()
    endif()
    get_target_property(location "${target}" IMPORTED_LOCATION)
    if(NOT location)
        get_target_property(location "${target}" IMPORTED_LOCATION_RELEASE)
    endif()
    if(NOT location MATCHES "\\.a$" OR location MATCHES "\\.dll\\.a$")
        return()
    endif()
    if(NOT PKG_CONFIG_FOUND)
        message(FATAL_ERROR "${target} is the static archive ${location}; "
            "pkg-config is needed to find the libraries it links")
    endif()

    string(MAKE_C_IDENTIFIER "STATIC_PKG_${module}" prefix)
    pkg_check_modules(${prefix} REQUIRED QUIET ${module})
    get_filename_component(archive_name "${location}" NAME_WE)
    string(REGEX REPLACE "^lib" "" archive_name "${archive_name}")

    set(search_paths)
    set(links)
    set(options)
    set(next_is_framework FALSE)
    foreach(flag IN LISTS ${prefix}_STATIC_LDFLAGS)
        if(next_is_framework)
            list(APPEND links "-framework ${flag}")
            set(next_is_framework FALSE)
        elseif(flag STREQUAL "-framework")
            set(next_is_framework TRUE)
        elseif(flag MATCHES "^-L(.+)")
            list(APPEND search_paths "${CMAKE_MATCH_1}")
        elseif(flag MATCHES "^-l(.+)")
            set(name "${CMAKE_MATCH_1}")
            if(name STREQUAL archive_name)
                continue()
            endif()
            string(MAKE_C_IDENTIFIER "${prefix}_${name}_LIBRARY" variable)
            find_library(${variable} NAMES ${name} HINTS ${search_paths} NO_DEFAULT_PATH)
            find_library(${variable} NAMES ${name})
            mark_as_advanced(${variable})
            if(${variable})
                list(APPEND links "${${variable}}")
            else()
                list(APPEND links "${name}")
            endif()
        else()
            list(APPEND options "${flag}")
        endif()
    endforeach()

    set_property(TARGET "${target}" APPEND PROPERTY INTERFACE_LINK_LIBRARIES ${links})
    if(options)
        set_property(TARGET "${target}" APPEND PROPERTY INTERFACE_LINK_OPTIONS ${options})
    endif()
endfunction()
