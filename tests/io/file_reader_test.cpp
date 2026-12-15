// io::FileReader: chunked reads, tail carry-over, end of input, errors, pipes and stdin.

#include "io/file_reader.hpp"

#include <fcntl.h>
#include <gtest/gtest.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <vector>

#include "test_files.hpp"

namespace {

using rialtix::io::FileReader;
using rialtix::test::Pipe;
using rialtix::test::TempFile;

// n bytes in a pattern that never repeats within 256 bytes, so misplaced bytes show up.
std::vector<std::byte> pattern(std::size_t n) {
    std::vector<std::byte> out(n);
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = static_cast<std::byte>((i * 7 + 3) % 256);
    }
    return out;
}

std::vector<std::byte> to_vector(std::span<const std::byte> s) {
    return {s.begin(), s.end()};
}

// Reads everything, consuming all buffered bytes after each refill.
std::vector<std::byte> read_all(FileReader& reader) {
    std::vector<std::byte> out;
    while (reader.refill()) {
        const auto chunk = reader.buffered();
        out.insert(out.end(), chunk.begin(), chunk.end());
        reader.consume(chunk.size());
    }
    return out;
}

TEST(FileReader, ReadsWholeFileInSmallChunks) {
    const auto data = pattern(1000);
    TempFile file(data);
    FileReader reader(file.path(), 7);

    std::vector<std::byte> got;
    while (reader.refill()) {
        EXPECT_LE(reader.buffered().size(), 7u);  // never more than one chunk per refill
        const auto chunk = reader.buffered();
        got.insert(got.end(), chunk.begin(), chunk.end());
        reader.consume(chunk.size());
    }

    EXPECT_EQ(got, data);
    EXPECT_EQ(reader.bytes_read(), 1000u);
    EXPECT_FALSE(reader.refill());  // stays at end of input
}

TEST(FileReader, CarriesUnconsumedTailToTheFront) {
    const auto data = pattern(20);
    TempFile file(data);
    FileReader reader(file.path(), 8);

    ASSERT_TRUE(reader.refill());
    EXPECT_EQ(to_vector(reader.buffered()),
              (std::vector<std::byte>(data.begin(), data.begin() + 8)));

    reader.consume(5);  // bytes 5, 6, 7 stay unconsumed
    ASSERT_TRUE(reader.refill());
    EXPECT_EQ(to_vector(reader.buffered()),
              (std::vector<std::byte>(data.begin() + 5, data.begin() + 16)));
}

TEST(FileReader, EndOfInputKeepsTheTail) {
    const auto data = pattern(10);
    TempFile file(data);
    FileReader reader(file.path(), 16);

    ASSERT_TRUE(reader.refill());
    reader.consume(4);
    EXPECT_FALSE(reader.refill());
    EXPECT_EQ(to_vector(reader.buffered()), (std::vector<std::byte>(data.begin() + 4, data.end())));
}

TEST(FileReader, EmptyFile) {
    TempFile file(std::span<const std::byte>{});
    FileReader reader(file.path());
    EXPECT_FALSE(reader.refill());
    EXPECT_TRUE(reader.buffered().empty());
    EXPECT_EQ(reader.bytes_read(), 0u);
}

TEST(FileReader, BadArgumentsThrow) {
    EXPECT_THROW(FileReader("/nonexistent/rialtix/input.itch"), std::system_error);
    const auto data = pattern(4);
    TempFile file(data);
    EXPECT_THROW(FileReader(file.path(), 0), std::invalid_argument);
}

// A caller that never consumes would make the tail grow past what the buffer can carry.
TEST(FileReader, TailLargerThanMaxTailThrows) {
    const auto data = pattern(FileReader::kMaxTail + 100);
    TempFile file(data);
    FileReader reader(file.path(), FileReader::kMaxTail + 100);

    ASSERT_TRUE(reader.refill());
    EXPECT_THROW(reader.refill(), std::length_error);
}

// The Phase 2 service streams `pigz -dc file.gz | rialtix_replay --file -`: a pipe delivers
// data in uneven pieces, and read() returns whatever has arrived.
TEST(FileReader, ReadsFromAPipeWrittenInUnevenPieces) {
    const auto data = pattern(200'000);  // larger than a pipe's 64 KiB buffer
    Pipe pipe;
    FileReader reader(pipe.read_path(), 4096);

    std::thread writer([&] {
        pipe.write_in_pieces(data, {1, 3, 4096, 17, 65'536, 2, 999});
        pipe.close_write();  // end of input for the reader
    });
    const auto got = read_all(reader);
    writer.join();

    EXPECT_EQ(got, data);
    EXPECT_EQ(reader.bytes_read(), data.size());
}

// "-" reads stdin, and destroying the reader leaves stdin open.
TEST(FileReader, ReadsStdinWithoutClosingIt) {
    const auto data = pattern(3000);
    Pipe pipe;
    pipe.write_in_pieces(data, {3000});  // fits in the pipe buffer, so no writer thread
    pipe.close_write();

    const int saved_stdin = ::dup(STDIN_FILENO);
    ASSERT_GE(saved_stdin, 0);
    ASSERT_EQ(::dup2(pipe.read_fd(), STDIN_FILENO), STDIN_FILENO);

    std::vector<std::byte> got;
    {
        FileReader reader("-", 500);
        got = read_all(reader);
    }
    const bool stdin_still_open = ::fcntl(STDIN_FILENO, F_GETFD) != -1;

    ::dup2(saved_stdin, STDIN_FILENO);  // restore the test process's real stdin
    ::close(saved_stdin);

    EXPECT_EQ(got, data);
    EXPECT_TRUE(stdin_still_open);
}

}  // namespace
