cmake_minimum_required(VERSION 3.24)
project(DARKZ_MK9_WINDOWS VERSION 0.1.0 LANGUAGES CXX)

include(CTest)

add_executable(darkz_host_probe
    src/host_probe.cpp
)
target_compile_features(darkz_host_probe PRIVATE cxx_std_20)

if(MSVC)
    target_compile_options(darkz_host_probe PRIVATE /W4 /permissive- /EHsc)
else()
    target_compile_options(darkz_host_probe PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(BUILD_TESTING)
    add_executable(darkz_architecture_tests
        tests/architecture_tests.cpp
    )
    target_compile_features(darkz_architecture_tests PRIVATE cxx_std_20)
    add_test(NAME architecture_contract COMMAND darkz_architecture_tests)
endif()
