# Generates rialtix/build_info.hpp on every build, so the commit hash written into reports
# stays current without re-running CMake. configure_file() only rewrites the header when its
# content changes, so an unchanged commit doesn't trigger recompiles.
#
# Reports (DESIGN.md §9.2) and the Phase 2 job cache key (§P2.2) both rely on this.

find_package(Git QUIET)

set(RIALTIX_GENERATED_DIR "${PROJECT_BINARY_DIR}/generated")
set(_rialtix_build_info_header "${RIALTIX_GENERATED_DIR}/rialtix/build_info.hpp")
string(TOUPPER "${CMAKE_BUILD_TYPE}" _rialtix_build_type_upper)

add_custom_target(rialtix_build_info_header
  COMMAND "${CMAKE_COMMAND}"
    "-DGIT_EXECUTABLE=${GIT_EXECUTABLE}"
    "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
    "-DTEMPLATE=${PROJECT_SOURCE_DIR}/cmake/build_info.hpp.in"
    "-DOUTPUT=${_rialtix_build_info_header}"
    "-DBUILD_TYPE=${CMAKE_BUILD_TYPE}"
    "-DCOMPILER=${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}"
    "-DCXX_FLAGS=${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${_rialtix_build_type_upper}}"
    "-DSANITIZERS=${RIALTIX_SANITIZERS}"
    "-DINVARIANTS=${RIALTIX_INVARIANTS}"
    -P "${PROJECT_SOURCE_DIR}/cmake/WriteBuildInfo.cmake"
  BYPRODUCTS "${_rialtix_build_info_header}"
  COMMENT "Updating build_info.hpp"
  VERBATIM)

add_library(rialtix_build_info INTERFACE)
add_library(rialtix::build_info ALIAS rialtix_build_info)
target_include_directories(rialtix_build_info INTERFACE "${RIALTIX_GENERATED_DIR}")
# Followed transitively: anything linking rialtix::build_info waits for the header.
add_dependencies(rialtix_build_info rialtix_build_info_header)
