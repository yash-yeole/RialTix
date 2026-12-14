# Components are added here as they are written (docs/DESIGN.md §10). Include paths are
# rooted at src/, so code writes #include "core/types.hpp".

# Header-only vocabulary shared by every component: types, events, concepts, big-endian loads.
add_library(rialtix_core INTERFACE)
add_library(rialtix::core ALIAS rialtix_core)
target_include_directories(rialtix_core INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(rialtix_core INTERFACE rialtix::options)
