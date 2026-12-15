#pragma once

// io::FileReader: sequential, chunked reading from any file descriptor (docs/DESIGN.md §6,
// decision 1). Works the same for a regular file, a pipe (`pigz -dc file.gz | ...`) or stdin,
// because it only ever calls read(): it never seeks and never asks for the file size.
//
// Usage (the feed loop in task 11 follows this pattern):
//   while (true) {
//       while (there is a complete frame at the front of buffered()) { use it; consume(size); }
//       if (!refill()) break;  // EOF: whatever is still buffered() is a truncated tail
//   }
//
// All I/O happens inside refill(), so timing refill() alone gives read_time (DESIGN.md §9.1).
// Spans from buffered() stay valid until the next refill(), which moves the bytes.

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace rialtix::io {

class FileReader {
public:
    // The largest unconsumed tail refill() can carry over: one whole frame with a 2-byte
    // length prefix (2 + 65,535 bytes). The buffer has this much room beyond `chunk`, so a
    // frame that straddles two reads always fits.
    static constexpr std::size_t kMaxTail = 2 + 65'535;
    static constexpr std::size_t kDefaultChunk = std::size_t{1} << 20;  // 1 MiB

    // Opens `path` for reading; "-" means stdin, which is used but never closed.
    // `chunk` is the most bytes one refill() reads. Throws std::system_error if the file cannot
    // be opened, std::invalid_argument if chunk is 0.
    explicit FileReader(const std::filesystem::path& path, std::size_t chunk = kDefaultChunk);
    ~FileReader();

    // Owns a file descriptor: neither copyable nor movable, so it is closed exactly once.
    FileReader(const FileReader&) = delete;
    FileReader& operator=(const FileReader&) = delete;
    FileReader(FileReader&&) = delete;
    FileReader& operator=(FileReader&&) = delete;

    // Bytes read but not yet consumed.
    std::span<const std::byte> buffered() const noexcept {
        return {buffer_.data() + begin_, end_ - begin_};
    }

    // Marks the first n buffered bytes as used. Requires n <= buffered().size().
    void consume(std::size_t n) noexcept {
        assert(n <= end_ - begin_);
        begin_ += n;
    }

    // Moves the unconsumed tail to the front of the buffer, then read()s up to `chunk` more
    // bytes after it. Returns false at end of input (the tail is kept). One call may return
    // fewer bytes than asked for: pipes deliver whatever is available. Retries on EINTR;
    // throws std::system_error on a read error, std::length_error if the tail exceeds kMaxTail.
    bool refill();

    // Total bytes read from the descriptor so far.
    std::uint64_t bytes_read() const noexcept { return bytes_read_; }

private:
    int fd_ = -1;
    bool owns_fd_ = false;
    std::size_t chunk_;
    std::vector<std::byte> buffer_;  // chunk_ + kMaxTail bytes
    std::size_t begin_ = 0;          // first unconsumed byte
    std::size_t end_ = 0;            // one past the last byte read
    std::uint64_t bytes_read_ = 0;
};

}  // namespace rialtix::io
