#include "io/file_reader.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <string>
#include <system_error>

using namespace std;

namespace rialtix::io {

FileReader::FileReader(const filesystem::path& path, size_t chunk) : chunk_(chunk) {
    if (chunk == 0) {
        throw invalid_argument("FileReader: chunk must be at least 1 byte");
    }
    if (path == "-") {
        fd_ = STDIN_FILENO;  // borrowed: the process owns stdin
        owns_fd_ = false;
    } else {
        fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd_ < 0) {
            throw system_error(errno, generic_category(), "cannot open " + path.string());
        }
        owns_fd_ = true;
    }
    buffer_.resize(chunk_ + kMaxTail);
}

FileReader::~FileReader() {
    if (owns_fd_) {
        ::close(fd_);  // nothing useful to do about a close error on a read-only file
    }
}

bool FileReader::refill() {
    const size_t tail = end_ - begin_;
    if (tail > kMaxTail) {
        throw length_error("FileReader: unconsumed tail of " + to_string(tail) +
                           " bytes is larger than kMaxTail");
    }
    if (begin_ != 0 && tail != 0) {
        memmove(buffer_.data(), buffer_.data() + begin_, tail);  // the only copy besides read()
    }
    begin_ = 0;
    end_ = tail;

    while (true) {
        const ssize_t n = ::read(fd_, buffer_.data() + end_, chunk_);  // room: chunk_ + kMaxTail
        if (n > 0) {
            end_ += static_cast<size_t>(n);
            bytes_read_ += static_cast<uint64_t>(n);
            return true;
        }
        if (n == 0) {
            return false;  // end of input
        }
        if (errno != EINTR) {
            throw system_error(errno, generic_category(), "read failed");
        }
        // EINTR: a signal arrived before any data; try again.
    }
}

}  // namespace rialtix::io
