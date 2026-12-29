cmake_minimum_required(VERSION 3.20)

# Before `project`, which would make it a debug build with MSVC.
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type")
endif()

project(gblanes VERSION 0.1.0 DESCRIPTION "Lane-based static analyzer for Game Boy ROMs" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(GBLANES_ASAN "Build with AddressSanitizer" OFF)

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /EHsc)
  if(GBLANES_ASAN)
    add_compile_options(/fsanitize=address /Zi)
    add_link_options(/INCREMENTAL:NO /DEBUG)
  endif()
else()
  add_compile_options(-Wall -Wextra)
  if(GBLANES_ASAN)
    add_compile_options(-fsanitize=address -g)
    add_link_options(-fsanitize=address)
  endif()
endif()

include(CheckIPOSupported)
check_ipo_supported(RESULT GBLANES_IPO OUTPUT GBLANES_IPO_WHY LANGUAGES CXX)
if(GBLANES_IPO AND NOT GBLANES_ASAN)
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
endif()

add_library(gblanes_core STATIC
  src/analysis.cpp
  src/decode.cpp
  src/disk.cpp
  src/eval.cpp
  src/globals.cpp
  src/sat.cpp
  src/expr.cpp
  src/liveness.cpp
  src/output.cpp
  src/pmap.cpp
  src/rom.cpp
  src/state.cpp
  src/values.cpp)
target_include_directories(gblanes_core PUBLIC src)

add_executable(gblanes src/main.cpp)
target_link_libraries(gblanes PRIVATE gblanes_core)

add_executable(recall examples/recall.cpp)
target_link_libraries(recall PRIVATE gblanes_core)

# Trees are walked recursively, and 1 MB of stack is the default on Windows.
if(MSVC)
  target_link_options(gblanes PRIVATE /STACK:16777216)
  target_link_options(recall PRIVATE /STACK:16777216)
endif()

enable_testing()
foreach(test units programs)
  add_executable(${test} tests/${test}.cpp)
  target_link_libraries(${test} PRIVATE gblanes_core)
  add_test(NAME ${test} COMMAND ${test})
endforeach()
target_compile_definitions(programs PRIVATE GBLANES_ROMS="${CMAKE_CURRENT_SOURCE_DIR}/../tests/roms")

find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME sweep COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/sweep_test.py)
endif()
