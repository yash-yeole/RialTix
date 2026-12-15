#pragma once

// How much of a file is in the page cache right now (docs/DESIGN.md §9.1: "cache state" is
// recorded before every run). Same method as `fincore`: map the file, ask mincore() which pages
// are resident, unmap. Nothing is read, so measuring does not change the answer.
//
// Limits:
// - Only the cache of the machine this runs on. Under WSL, Windows may also cache the virtual
//   disk, and that layer is invisible here (docs/environment.md).
// - Linux reports residency for file mappings only to the file's owner or a process that could
//   write it; anyone else may see 0.

#include <cstdint>
#include <filesystem>
#include <optional>

namespace rialtix::io {

struct PageCacheResidency {
    std::uint64_t resident_bytes = 0;
    std::uint64_t file_bytes = 0;
};

// nullopt for "-" (stdin), a pipe or anything that is not a regular file, or if the file
// cannot be opened or mapped.
std::optional<PageCacheResidency> page_cache_residency(const std::filesystem::path& path);

}  // namespace rialtix::io
