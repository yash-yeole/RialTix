# Debug presets run under ASan and UBSan. The v2 book is built on indices into vectors
# (pool slots, level arrays), where an off-by-one corrupts memory silently without them.
# -fno-sanitize-recover=all makes the first report fatal, so a test cannot pass after
# undefined behaviour.
if(RIALTIX_SANITIZERS)
  set(_rialtix_sanitize -fsanitize=address,undefined -fno-sanitize-recover=all)
  target_compile_options(rialtix_options INTERFACE ${_rialtix_sanitize} -fno-omit-frame-pointer)
  target_link_options(rialtix_options INTERFACE ${_rialtix_sanitize})

  # Bounds-checked operator[] and front()/back() in libstdc++ (used by both GCC and Clang here).
  target_compile_definitions(rialtix_options INTERFACE _GLIBCXX_ASSERTIONS)
endif()
