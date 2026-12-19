# Host unit tests for the pure (Kodi-independent) parts: Hls and NasStore.
# Run with tools/run-tests.sh (Docker) or:  cmake -S tests -B build/tests && cmake --build build/tests && ctest --test-dir build/tests
cmake_minimum_required(VERSION 3.5)
project(sledovanitv_tests CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_path(JSONCPP_INCLUDE_DIR json/json.h PATH_SUFFIXES jsoncpp)
find_library(JSONCPP_LIBRARY jsoncpp)
if(NOT JSONCPP_INCLUDE_DIR OR NOT JSONCPP_LIBRARY)
  message(FATAL_ERROR "jsoncpp not found (apt install libjsoncpp-dev)")
endif()

add_executable(sledovanitv_tests
  test_main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../src/Hls.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../src/NasStore.cpp)
target_include_directories(sledovanitv_tests PRIVATE ${JSONCPP_INCLUDE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(sledovanitv_tests PRIVATE ${JSONCPP_LIBRARY})
target_compile_options(sledovanitv_tests PRIVATE -Wall -Wextra)
target_compile_definitions(sledovanitv_tests PRIVATE FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

enable_testing()
add_test(NAME unit COMMAND sledovanitv_tests)
