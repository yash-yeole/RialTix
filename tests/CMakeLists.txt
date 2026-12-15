# One GoogleTest binary for the whole project (docs/DESIGN.md §8). Add test files to the
# list as components land; subfolders mirror src/ (tests/core, tests/book, ...).
add_executable(rialtix_tests
  build_info_test.cpp
  core/core_types_test.cpp
  core/endian_test.cpp
  book/order_book_test.cpp
  book/order_book_random_test.cpp
  book/order_book_v1_invariants_test.cpp
  book/book_manager_test.cpp
  io/file_reader_test.cpp
  io/page_cache_test.cpp
  itch/framing_test.cpp
  itch/parser_test.cpp
  itch/feed_test.cpp
  stats/clock_test.cpp
  stats/resources_test.cpp
  replay/options_test.cpp
  replay/replay_test.cpp
  replay/snapshot_test.cpp)

# The pipe tests use a writer thread.
find_package(Threads REQUIRED)

target_link_libraries(rialtix_tests PRIVATE
  rialtix::options
  rialtix::core
  rialtix::book
  rialtix::io
  rialtix::itch
  rialtix::stats
  rialtix::replay
  rialtix::build_info
  Threads::Threads
  GTest::gtest_main)

# Test helpers shared across subfolders (e.g. "test_files.hpp").
target_include_directories(rialtix_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

include(GoogleTest)
# PRE_TEST lists the tests when ctest runs rather than at build time, so a sanitizer report
# during discovery shows up as a test failure instead of a broken build.
gtest_discover_tests(rialtix_tests DISCOVERY_MODE PRE_TEST)
