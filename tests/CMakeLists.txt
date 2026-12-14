# One GoogleTest binary for the whole project (docs/DESIGN.md §8). Add test files to the
# list as components land; subfolders mirror src/ (tests/core, tests/book, ...).
add_executable(rialtix_tests
  build_info_test.cpp)

target_link_libraries(rialtix_tests PRIVATE
  rialtix::options
  rialtix::core
  rialtix::build_info
  GTest::gtest_main)

include(GoogleTest)
# PRE_TEST lists the tests when ctest runs rather than at build time, so a sanitizer report
# during discovery shows up as a test failure instead of a broken build.
gtest_discover_tests(rialtix_tests DISCOVERY_MODE PRE_TEST)
