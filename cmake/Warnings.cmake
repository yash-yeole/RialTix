# Warnings for RialTix's own code. -Wconversion and -Wsign-conversion matter most here: the
# parser narrows big-endian fields into typed integers, and silent narrowing is exactly the
# kind of bug the compiler should catch.
target_compile_options(rialtix_options INTERFACE
  -Wall
  -Wextra
  -Wpedantic
  -Wconversion
  -Wsign-conversion
  -Wshadow
  -Wold-style-cast
  -Wnon-virtual-dtor)

if(RIALTIX_WARNINGS_AS_ERRORS)
  target_compile_options(rialtix_options INTERFACE -Werror)
endif()
