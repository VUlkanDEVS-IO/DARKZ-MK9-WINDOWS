cmake_minimum_required(VERSION 3.24)
project(DARKZ_MK9_WINDOWS VERSION 0.3.0 LANGUAGES CXX)

include(CTest)

add_executable(darkz_host_probe
    src/host_probe.cpp
)
target_compile_features(darkz_host_probe PRIVATE cxx_std_20)

add_library(darkz_assets STATIC
    src/assets/asset_stream.cpp
)
target_include_directories(darkz_assets PUBLIC src)
target_compile_features(darkz_assets PUBLIC cxx_std_20)

if(WIN32)
    add_library(darkz_graphics_d3d11 STATIC
        src/graphics/d3d11_renderer.cpp
    )
    target_include_directories(darkz_graphics_d3d11 PUBLIC src)
    target_compile_features(darkz_graphics_d3d11 PUBLIC cxx_std_20)
    target_link_libraries(darkz_graphics_d3d11 PUBLIC d3d11 dxgi)
endif()

if(MSVC)
    foreach(target darkz_host_probe darkz_assets)
        target_compile_options(${target} PRIVATE /W4 /permissive- /EHsc)
    endforeach()
    if(WIN32)
        target_compile_options(darkz_graphics_d3d11 PRIVATE /W4 /permissive- /EHsc)
    endif()
else()
    foreach(target darkz_host_probe darkz_assets)
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endforeach()
endif()

if(BUILD_TESTING)
    add_executable(darkz_architecture_tests tests/architecture_tests.cpp)
    target_compile_features(darkz_architecture_tests PRIVATE cxx_std_20)
    add_test(NAME architecture_contract COMMAND darkz_architecture_tests)

    add_executable(darkz_asset_stream_tests tests/asset_stream_tests.cpp)
    target_link_libraries(darkz_asset_stream_tests PRIVATE darkz_assets)
    target_compile_features(darkz_asset_stream_tests PRIVATE cxx_std_20)
    add_test(NAME asset_stream_contract COMMAND darkz_asset_stream_tests)
endif()
