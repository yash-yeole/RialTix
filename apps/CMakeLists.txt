# Command-line tools: thin mains over the libraries (docs/DESIGN.md §3).

# One pass over an ITCH file: message counts, parse-only throughput, full-day integrity checks.
add_executable(rialtix_itch_stats itch_stats.cpp)
target_link_libraries(rialtix_itch_stats PRIVATE
  rialtix::options
  rialtix::itch
  rialtix::build_info)

# Replays an ITCH file through the order books: counts, timing, digest, peak RSS, JSON report.
add_executable(rialtix_replay replay.cpp)
target_link_libraries(rialtix_replay PRIVATE
  rialtix::options
  rialtix::replay)
