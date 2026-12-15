cmake_minimum_required(VERSION 3.25)

project(rialtix
  VERSION 0.1.0
  DESCRIPTION "Nasdaq TotalView-ITCH 5.0 feed handler and limit order book"
  LANGUAGES CXX)

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  message(FATAL_ERROR "RialTix supports GCC and Clang only (found ${CMAKE_CXX_COMPILER_ID}).")
endif()

# Presets always set a build type; this covers a plain `cmake -B build`.
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(RIALTIX_BUILD_TESTS "Build the unit tests" ON)
option(RIALTIX_WARNINGS_AS_ERRORS "Treat compiler warnings as errors (CI turns this on)" OFF)
option(RIALTIX_SANITIZERS "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(RIALTIX_INVARIANTS "Check order-book invariants after every operation (slow)" OFF)

# Optional: ccache makes rebuilds after small edits much faster.
find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
  set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
endif()

# Every RialTix target links rialtix::options to get the same warnings, sanitizers and
# debug checks. Third-party code (GoogleTest) does not, so its warnings never fail our build.
add_library(rialtix_options INTERFACE)
add_library(rialtix::options ALIAS rialtix_options)

include(cmake/Warnings.cmake)
include(cmake/Sanitizers.cmake)
include(cmake/BuildInfo.cmake)

if(RIALTIX_INVARIANTS)
  target_compile_definitions(rialtix_options INTERFACE RIALTIX_CHECK_INVARIANTS=1)
endif()

add_subdirectory(src)
add_subdirectory(apps)

if(RIALTIX_BUILD_TESTS)
  enable_testing()
  include(cmake/Dependencies.cmake)
  add_subdirectory(tests)
endif()
