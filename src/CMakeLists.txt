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
