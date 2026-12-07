# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.21)
project(dxflip_embed LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 REQUIRED COMPONENTS Gui Widgets)

add_executable(dxflip_embed main.cpp)
target_link_libraries(dxflip_embed PRIVATE Qt6::Gui Qt6::Widgets opengl32 d3d11 dxgi)
