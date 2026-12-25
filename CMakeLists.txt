cmake_minimum_required(VERSION 3.25)
project(DARKZ_MK9_WINDOWS VERSION 0.5.0 LANGUAGES CXX)

include(CTest)
include(FetchContent)

# Dynarmic's bundled robin-map subproject has a legacy minimum version;
# CMake 4.x requires an explicit compatibility policy floor.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5.0)
if(POLICY CMP0167)
    cmake_policy(SET CMP0167 NEW)
endif()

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

# The Vita executable is ARMv7-A/Thumb2. Dynarmic translates its A32 code
# blocks to the native x86-64 host; only the A32 frontend is needed here.
if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(DYNARMIC_FRONTENDS "A32" CACHE STRING "" FORCE)
    set(DYNARMIC_USE_BUNDLED_EXTERNALS ON CACHE BOOL "" FORCE)
    set(DYNARMIC_TESTS OFF CACHE BOOL "" FORCE)
    set(DYNARMIC_USE_LLVM OFF CACHE BOOL "" FORCE)
    set(DYNARMIC_USE_PRECOMPILED_HEADERS OFF CACHE BOOL "" FORCE)
    set(DYNARMIC_ENABLE_CPU_FEATURE_DETECTION ON CACHE BOOL "" FORCE)

    FetchContent_Declare(
        dynarmic
        GIT_REPOSITORY https://github.com/lioncash/dynarmic.git
        GIT_TAG a41c380246d3d9f9874f0f792d234dc0cc17c180
        GIT_SHALLOW FALSE
        GIT_SUBMODULES_RECURSE TRUE
    )
    FetchContent_MakeAvailable(dynarmic)

    # Dynarmic includes Boost headers in its own translation units. Resolve
    # the actual include root explicitly: this works with vcpkg manifest mode
    # (build/vcpkg_installed/<triplet>/include) and standalone Boost SDKs.
    set(_darkz_boost_include "")
    if(Boost_INCLUDE_DIR AND EXISTS "${Boost_INCLUDE_DIR}/boost/variant.hpp")
        set(_darkz_boost_include "${Boost_INCLUDE_DIR}")
    elseif(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
        set(_darkz_vcpkg_boost_include
            "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/include")
        if(EXISTS "${_darkz_vcpkg_boost_include}/boost/variant.hpp")
            set(_darkz_boost_include "${_darkz_vcpkg_boost_include}")
        endif()
    endif()

    if(NOT _darkz_boost_include)
        message(FATAL_ERROR
            "Boost headers were not found. Expected boost/variant.hpp under "
            "Boost_INCLUDE_DIR or the vcpkg installed include directory.")
    endif()

    message(STATUS "Dynarmic Boost headers: ${_darkz_boost_include}")
    target_include_directories(dynarmic SYSTEM PUBLIC "${_darkz_boost_include}")

    add_library(darkz_arm_runtime STATIC
        src/cpu/guest_memory.cpp
        src/cpu/import_dispatcher.cpp
        src/cpu/libc_hle.cpp
        src/cpu/cxx_abi_hle.cpp
        src/cpu/vita_kernel_hle.cpp
        src/cpu/vita_elf_loader.cpp
        src/cpu/vita_import_registry.cpp
        src/cpu/arm_jit_runtime.cpp
    )
    target_include_directories(darkz_arm_runtime PUBLIC src)
    target_compile_features(darkz_arm_runtime PUBLIC cxx_std_20)
    target_link_libraries(darkz_arm_runtime PUBLIC dynarmic)

    add_executable(darkz_vita_elf_probe src/vita_elf_probe.cpp)
    target_link_libraries(darkz_vita_elf_probe PRIVATE darkz_arm_runtime)
    target_compile_features(darkz_vita_elf_probe PRIVATE cxx_std_20)

    add_executable(darkz_vita_module_probe src/vita_module_probe.cpp)
    target_link_libraries(darkz_vita_module_probe PRIVATE darkz_arm_runtime)
    target_compile_features(darkz_vita_module_probe PRIVATE cxx_std_20)

    add_executable(darkz_mk9_boot_probe src/mk9_boot_probe.cpp)
    target_link_libraries(darkz_mk9_boot_probe PRIVATE darkz_arm_runtime)
    target_compile_features(darkz_mk9_boot_probe PRIVATE cxx_std_20)
endif()

if(MSVC)
    foreach(target darkz_host_probe darkz_assets)
        target_compile_options(${target} PRIVATE /W4 /permissive- /EHsc)
    endforeach()
    if(WIN32)
        target_compile_options(darkz_graphics_d3d11 PRIVATE /W4 /permissive- /EHsc)
    endif()
    if(TARGET darkz_arm_runtime)
        target_compile_options(darkz_arm_runtime PRIVATE /W4 /permissive- /EHsc)
    endif()
else()
    foreach(target darkz_host_probe darkz_assets)
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endforeach()
    if(TARGET darkz_arm_runtime)
        target_compile_options(darkz_arm_runtime PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()

if(BUILD_TESTING)
    add_executable(darkz_architecture_tests tests/architecture_tests.cpp)
    target_compile_features(darkz_architecture_tests PRIVATE cxx_std_20)
    add_test(NAME architecture_contract COMMAND darkz_architecture_tests)

    add_executable(darkz_asset_stream_tests tests/asset_stream_tests.cpp)
    target_link_libraries(darkz_asset_stream_tests PRIVATE darkz_assets)
    target_compile_features(darkz_asset_stream_tests PRIVATE cxx_std_20)
    add_test(NAME asset_stream_contract COMMAND darkz_asset_stream_tests)

    if(TARGET darkz_arm_runtime)
        add_executable(darkz_arm_jit_tests tests/arm_jit_tests.cpp)
        target_link_libraries(darkz_arm_jit_tests PRIVATE darkz_arm_runtime)
        target_compile_features(darkz_arm_jit_tests PRIVATE cxx_std_20)
        add_test(NAME arm_jit_import_dispatch COMMAND darkz_arm_jit_tests)

        add_executable(darkz_import_dispatch_tests tests/import_dispatch_tests.cpp)
        target_link_libraries(darkz_import_dispatch_tests PRIVATE darkz_arm_runtime)
        target_compile_features(darkz_import_dispatch_tests PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(darkz_import_dispatch_tests PRIVATE /W4 /permissive- /EHsc)
        else()
            target_compile_options(darkz_import_dispatch_tests PRIVATE -Wall -Wextra -Wpedantic)
        endif()
        add_test(NAME vita_import_hle_contract COMMAND darkz_import_dispatch_tests)

        add_executable(darkz_vita_runtime_loader_tests tests/vita_runtime_loader_tests.cpp)
        target_link_libraries(darkz_vita_runtime_loader_tests PRIVATE darkz_arm_runtime)
        target_compile_features(darkz_vita_runtime_loader_tests PRIVATE cxx_std_20)
        if(MSVC)
            target_compile_options(darkz_vita_runtime_loader_tests PRIVATE /W4 /permissive- /EHsc)
        else()
            target_compile_options(darkz_vita_runtime_loader_tests PRIVATE -Wall -Wextra -Wpedantic)
        endif()
        add_test(NAME vita_elf_loader_and_abi_contract COMMAND darkz_vita_runtime_loader_tests)
    endif()
endif()
