#include "io/page_cache.hpp"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <vector>

using namespace std;

namespace rialtix::io {

optional<PageCacheResidency> page_cache_residency(const filesystem::path& path) {
    if (path == "-") {
        return nullopt;
    }
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return nullopt;
    }
    struct stat info {};
    if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
        ::close(fd);
        return nullopt;
    }
    const auto size = static_cast<uint64_t>(info.st_size);
    if (size == 0) {
        ::close(fd);
        return PageCacheResidency{};
    }

    void* const mapping = ::mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, 0);
    ::close(fd);  // the mapping keeps the file alive
    if (mapping == MAP_FAILED) {
        return nullopt;
    }

    const auto page = static_cast<uint64_t>(::sysconf(_SC_PAGESIZE));
    vector<unsigned char> resident((size + page - 1) / page);
    optional<PageCacheResidency> result;
    if (::mincore(mapping, size, resident.data()) == 0) {
        uint64_t pages = 0;
        for (const unsigned char flag : resident) {
            pages += flag & 1u;
        }
        // The last page may be partly beyond the end of the file.
        result = PageCacheResidency{.resident_bytes = min(pages * page, size), .file_bytes = size};
    }
    ::munmap(mapping, size);
    return result;
}

}  // namespace rialtix::io
