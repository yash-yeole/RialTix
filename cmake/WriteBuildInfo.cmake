# Script mode (cmake -P), run at build time by the rialtix_build_info_header target.
# Inputs: GIT_EXECUTABLE SOURCE_DIR TEMPLATE OUTPUT BUILD_TYPE COMPILER CXX_FLAGS
#         SANITIZERS INVARIANTS

set(RIALTIX_GIT_COMMIT "unknown")
if(GIT_EXECUTABLE)
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" rev-parse --short=12 HEAD
    WORKING_DIRECTORY "${SOURCE_DIR}"
    OUTPUT_VARIABLE _commit
    RESULT_VARIABLE _result
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  if(_result EQUAL 0)
    set(RIALTIX_GIT_COMMIT "${_commit}")
    # A build with uncommitted changes to tracked files is marked, so its results are never
    # mistaken for (or cached as) the clean commit's.
    execute_process(
      COMMAND "${GIT_EXECUTABLE}" status --porcelain --untracked-files=no
      WORKING_DIRECTORY "${SOURCE_DIR}"
      OUTPUT_VARIABLE _status
      ERROR_QUIET)
    if(NOT _status STREQUAL "")
      string(APPEND RIALTIX_GIT_COMMIT "-dirty")
    endif()
  endif()
endif()

string(STRIP "${CXX_FLAGS}" CXX_FLAGS)

if(SANITIZERS)
  set(RIALTIX_SANITIZERS_BOOL true)
else()
  set(RIALTIX_SANITIZERS_BOOL false)
endif()

if(INVARIANTS)
  set(RIALTIX_INVARIANTS_BOOL true)
else()
  set(RIALTIX_INVARIANTS_BOOL false)
endif()

configure_file("${TEMPLATE}" "${OUTPUT}" @ONLY)
