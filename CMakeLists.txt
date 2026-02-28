cmake_minimum_required(VERSION 3.15)
project(netvar_dumper LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_OSX_ARCHITECTURES "x86_64")

add_library(netvar_dumper SHARED
    src/main.cpp
    src/dumper.cpp
)

target_include_directories(netvar_dumper PRIVATE src)

# Link dl for dlopen/dlsym
target_link_libraries(netvar_dumper PRIVATE dl)

target_compile_options(netvar_dumper PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)

target_link_options(netvar_dumper PRIVATE -undefined dynamic_lookup)

if(CMAKE_BUILD_TYPE STREQUAL "Release")
    target_link_options(netvar_dumper PRIVATE -s)
endif()
