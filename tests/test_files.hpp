#pragma once

// Test helpers for code that reads files: a temporary file that deletes itself, and a pipe.
// Test data is always built by hand in the test; real market data is never used (DESIGN §P2.5).

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace rialtix::test {

// A file with the given contents in the system temp directory, removed on destruction.
class TempFile {
public:
    explicit TempFile(std::span<const std::byte> contents) {
        static int counter = 0;
        path_ = std::filesystem::temp_directory_path() /
                ("rialtix_test_" + std::to_string(::getpid()) + "_" + std::to_string(counter++));
        std::ofstream out(path_, std::ios::binary);
        out.write(reinterpret_cast<const char*>(contents.data()),
                  static_cast<std::streamsize>(contents.size()));
        if (!out) {
            throw std::runtime_error("cannot write " + path_.string());
        }
    }
    ~TempFile() {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }
    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;

    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

// An anonymous pipe; both ends are closed on destruction unless closed earlier.
class Pipe {
public:
    Pipe() {
        if (::pipe2(fds_, O_CLOEXEC) != 0) {
            throw std::runtime_error("pipe2 failed");
        }
    }
    ~Pipe() {
        close_read();
        close_write();
    }
    Pipe(const Pipe&) = delete;
    Pipe& operator=(const Pipe&) = delete;

    int read_fd() const { return fds_[0]; }
    int write_fd() const { return fds_[1]; }

    // The read end as a path that open() accepts, so FileReader can read the pipe by name.
    std::filesystem::path read_path() const { return "/dev/fd/" + std::to_string(fds_[0]); }

    // Writes everything, in pieces of the given sizes (cycled), to vary what each read() sees.
    void write_in_pieces(std::span<const std::byte> data, const std::vector<std::size_t>& sizes) {
        std::size_t done = 0;
        for (std::size_t i = 0; done < data.size(); ++i) {
            const std::size_t want = std::min(sizes[i % sizes.size()], data.size() - done);
            const ssize_t n = ::write(fds_[1], data.data() + done, want);
            if (n <= 0) {
                throw std::runtime_error("pipe write failed");
            }
            done += static_cast<std::size_t>(n);
        }
    }

    void close_read() { close_end(fds_[0]); }
    void close_write() { close_end(fds_[1]); }

private:
    static void close_end(int& fd) {
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
    }
    int fds_[2] = {-1, -1};
};

}  // namespace rialtix::test
