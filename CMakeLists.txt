cmake_minimum_required(VERSION 3.20)
project(MiniColumn VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(MINICOL_BUILD_TESTS "Build GoogleTest unit/integration tests" ON)
option(MINICOL_BUILD_BENCHMARKS "Build Google Benchmark micro-benchmarks" ON)
option(MINICOL_WARNINGS_AS_ERRORS "Treat warnings in MiniColumn code as errors" OFF)
set(MINICOL_SANITIZE "" CACHE STRING
    "Sanitizers, e.g. 'address,undefined' or 'thread' (empty = none)")

# Sanitizer flags are applied globally so that fetched dependencies match.
if(MINICOL_SANITIZE)
  add_compile_options(-fsanitize=${MINICOL_SANITIZE} -fno-omit-frame-pointer
                      -fno-sanitize-recover=all)
  add_link_options(-fsanitize=${MINICOL_SANITIZE})
endif()

find_package(Threads REQUIRED)

# Warning flags only apply to our own targets (not to fetched dependencies).
add_library(minicol_warnings INTERFACE)
target_compile_options(minicol_warnings INTERFACE
  -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
if(MINICOL_WARNINGS_AS_ERRORS)
  target_compile_options(minicol_warnings INTERFACE -Werror)
endif()

# Every .cpp below src/ except the CLI entry point is part of the library.
file(GLOB_RECURSE MINICOL_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
list(FILTER MINICOL_SOURCES EXCLUDE REGEX "/src/cli/")

add_library(minicol_core STATIC ${MINICOL_SOURCES})
target_include_directories(minicol_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(minicol_core PUBLIC Threads::Threads)
target_link_libraries(minicol_core PRIVATE minicol_warnings)

add_executable(minicol src/cli/main.cpp)
target_link_libraries(minicol PRIVATE minicol_core minicol_warnings)

if(MINICOL_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(MINICOL_BUILD_BENCHMARKS)
  add_subdirectory(benchmarks)
endif()
