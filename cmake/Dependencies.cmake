# Third-party code, fetched at configure time and pinned by release tag and SHA-256 so every
# build compiles identical sources. SYSTEM marks their headers as system headers, so our
# strict warnings don't fire inside them.
include(FetchContent)

set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)

FetchContent_Declare(googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.18.0.tar.gz
  URL_HASH SHA256=6e3191c1455468b3fc35a417fb565c1c5071aee1b7e7f85e30cf48a98d37d8b5
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SYSTEM)
FetchContent_MakeAvailable(googletest)

# Google Benchmark is added here, pinned the same way, when bench/ is created (task 23).
