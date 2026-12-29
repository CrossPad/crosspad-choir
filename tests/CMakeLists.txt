# Host tests for the choir's sound and its harmony, no LVGL, no board:
#   cmake -S tests -B tests/build && cmake --build tests/build && ctest --test-dir tests/build
# crosspad-core is used for one header; by default it is the sibling component
# of a platform checkout, else pass -DCROSSPAD_CORE_DIR=<path>.
# choir_render SCORE OUT.wav plays a score (tools/demo.score) through the engine.

cmake_minimum_required(VERSION 3.14)
project(crosspad-choir-tests CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CROSSPAD_CORE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../crosspad-core"
    CACHE PATH "crosspad-core checkout (headers)")

include(FetchContent)
FetchContent_Declare(
    Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG        v3.5.0
)
FetchContent_MakeAvailable(Catch2)

include(CTest)
include(Catch)

add_library(choir_engine STATIC ${CMAKE_CURRENT_SOURCE_DIR}/../src/ChoirEngine.cpp)
target_include_directories(choir_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../src ${CROSSPAD_CORE_DIR}/include)
target_compile_options(choir_engine PUBLIC -Wall -Wextra -O2)

add_executable(choir_render ${CMAKE_CURRENT_SOURCE_DIR}/../tools/render.cpp)
target_link_libraries(choir_render PRIVATE choir_engine)

add_executable(crosspad_choir_tests test_choir_engine.cpp test_choir_harmony.cpp)
target_link_libraries(crosspad_choir_tests PRIVATE choir_engine Catch2::Catch2WithMain)
catch_discover_tests(crosspad_choir_tests)
