# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.21)
project(wgpu_embed_check LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Gui GuiPrivate Widgets OpenGL OpenGLWidgets)

if(NOT DEFINED ENV{WGPU_NATIVE_INCLUDE} OR NOT DEFINED ENV{WGPU_NATIVE_LIB})
    message(FATAL_ERROR "run inside scripts/perf/wgpu-embed/env.nix (build.sh)")
endif()

add_executable(wgpu_embed_check wgpu_embed_check.cpp)
target_include_directories(wgpu_embed_check PRIVATE $ENV{WGPU_NATIVE_INCLUDE})
target_link_libraries(wgpu_embed_check PRIVATE
    Qt6::Gui Qt6::GuiPrivate Qt6::Widgets Qt6::OpenGL Qt6::OpenGLWidgets
    $ENV{WGPU_NATIVE_LIB})

if(APPLE)
    enable_language(OBJCXX)
    target_sources(wgpu_embed_check PRIVATE metal_layer.mm)
    set_source_files_properties(metal_layer.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_link_libraries(wgpu_embed_check PRIVATE "-framework AppKit" "-framework QuartzCore" "-framework Metal")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Wayland presentation feedback (wp_presentation) for the display time of
    # every frame; see PresentationFeedback in wgpu_embed_check.cpp.
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
    pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
    find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
    set(protocol ${WAYLAND_PROTOCOLS_DIR}/stable/presentation-time/presentation-time.xml)
    add_custom_command(
        OUTPUT presentation-time-client-protocol.h presentation-time-protocol.c
        COMMAND ${WAYLAND_SCANNER} client-header ${protocol} presentation-time-client-protocol.h
        COMMAND ${WAYLAND_SCANNER} private-code ${protocol} presentation-time-protocol.c
        DEPENDS ${protocol})
    enable_language(C)
    target_sources(wgpu_embed_check PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/presentation-time-protocol.c
        ${CMAKE_CURRENT_BINARY_DIR}/presentation-time-client-protocol.h)
    target_include_directories(wgpu_embed_check PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
    target_link_libraries(wgpu_embed_check PRIVATE PkgConfig::WAYLAND_CLIENT)
    target_compile_definitions(wgpu_embed_check PRIVATE WGPU_EMBED_PRESENTATION_FEEDBACK)

    # The vulkan and rhi canvases: Vulkan without wgpu, and QRhiWidget on
    # Vulkan. Both use the compose shaders that qsb compiles to SPIR-V only;
    # the fragment shader's texelFetch has no GLSL ES 1.00 form.
    find_package(Qt6 REQUIRED COMPONENTS ShaderTools)
    find_package(Vulkan REQUIRED)
    qt_add_shaders(wgpu_embed_check "compose_shaders" PREFIX "/" NOGLSL NOHLSL NOMSL
        FILES compose.vert compose.frag)
    target_link_libraries(wgpu_embed_check PRIVATE Vulkan::Vulkan)
    target_compile_definitions(wgpu_embed_check PRIVATE WGPU_EMBED_VULKAN)
endif()
