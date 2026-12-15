# Components are added here as they are written (docs/DESIGN.md §10). Include paths are
# rooted at src/, so code writes #include "core/types.hpp".

# Header-only vocabulary shared by every component: types, events, concepts, big-endian loads.
add_library(rialtix_core INTERFACE)
add_library(rialtix::core ALIAS rialtix_core)
target_include_directories(rialtix_core INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(rialtix_core INTERFACE rialtix::options)

# Order books (v1 now, v2 later). Depends on core only: no io/ or itch/ (CI checks this).
add_library(rialtix_book STATIC
  book/order_book_v1.cpp)
add_library(rialtix::book ALIAS rialtix_book)
target_link_libraries(rialtix_book PUBLIC rialtix::core)

# Sequential reading from any file descriptor (file, pipe, stdin). Knows nothing about ITCH.
add_library(rialtix_io STATIC
  io/file_reader.cpp)
add_library(rialtix::io ALIAS rialtix_io)
target_link_libraries(rialtix_io PUBLIC rialtix::core)

# Everything Nasdaq-specific: spec constants, framing, parser and the feed loop. Header-only:
# the parser and feed loop are templates over the sink.
add_library(rialtix_itch INTERFACE)
add_library(rialtix::itch ALIAS rialtix_itch)
target_link_libraries(rialtix_itch INTERFACE rialtix::core rialtix::io)
