# Native unit tests for the engine-independent core (src/core).  No Geode, no Geometry Dash.
#
#   cmake -S tests -B build-tests -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-tests && ctest --test-dir build-tests --output-on-failure
cmake_minimum_required(VERSION 3.15)
project(autopathfinder_core_tests CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

file(GLOB CORE_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../src/core/*.cpp)
file(GLOB TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)

add_executable(core_tests ${CORE_SOURCES} ${TEST_SOURCES})
target_include_directories(core_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src/core ${CMAKE_CURRENT_SOURCE_DIR})
if (MSVC)
    target_compile_options(core_tests PRIVATE /W4 /permissive-)
else()
    target_compile_options(core_tests PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()
add_test(NAME core_tests COMMAND core_tests)
