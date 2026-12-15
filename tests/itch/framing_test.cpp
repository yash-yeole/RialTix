// itch::next_frame, alone and together with FileReader: frames split across reads, zero-length
// and maximum-length frames, and truncated input. The drain loop below is the same pattern the
// feed loop (task 11) uses.

#include "itch/framing.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "io/file_reader.hpp"
#include "test_files.hpp"

namespace {

using rialtix::io::FileReader;
using rialtix::itch::next_frame;
using rialtix::test::TempFile;
using Bytes = std::vector<std::byte>;

// A payload of `length` bytes, distinct per frame thanks to `seed`.
Bytes payload(std::size_t length, std::uint8_t seed) {
    Bytes out(length);
    for (std::size_t i = 0; i < length; ++i) {
        out[i] = static_cast<std::byte>((seed + i) % 256);
    }
    return out;
}

// Appends [2-byte big-endian length][payload] to `stream`.
void append_frame(Bytes& stream, const Bytes& body) {
    stream.push_back(static_cast<std::byte>(body.size() >> 8));
    stream.push_back(static_cast<std::byte>(body.size() & 0xff));
    stream.insert(stream.end(), body.begin(), body.end());
}

struct Drained {
    std::vector<Bytes> payloads;
    Bytes leftover;  // non-empty at end of input = truncated tail
};

// Takes every complete frame, refilling when none is left, until end of input.
Drained drain(FileReader& reader) {
    Drained out;
    while (true) {
        while (const auto frame = next_frame(reader.buffered())) {
            out.payloads.emplace_back(frame->payload.begin(), frame->payload.end());
            reader.consume(frame->wire_size);
        }
        if (!reader.refill()) {
            break;
        }
    }
    const auto rest = reader.buffered();
    out.leftover.assign(rest.begin(), rest.end());
    return out;
}

// Frames of many sizes, including 0, built so that frame boundaries fall at every position
// within a 7-byte read.
std::vector<Bytes> sample_payloads() {
    std::vector<Bytes> bodies;
    for (std::size_t length = 0; length <= 40; ++length) {
        bodies.push_back(payload(length, static_cast<std::uint8_t>(length)));
    }
    for (const std::size_t length : {0u, 12u, 36u, 0u, 300u, 1u}) {
        bodies.push_back(payload(length, 0xa5));
    }
    return bodies;
}

Bytes stream_of(const std::vector<Bytes>& bodies) {
    Bytes stream;
    for (const Bytes& body : bodies) {
        append_frame(stream, body);
    }
    return stream;
}

// ---- next_frame on a buffer ----------------------------------------------------------------

TEST(NextFrame, NeedsMoreBytes) {
    const Bytes three = {std::byte{0x00}, std::byte{0x03}, std::byte{'a'}};
    EXPECT_FALSE(next_frame({}).has_value());
    EXPECT_FALSE(next_frame(std::span(three).first(1)).has_value());  // half a length prefix
    EXPECT_FALSE(next_frame(three).has_value());                      // 1 of 3 payload bytes
}

TEST(NextFrame, ReturnsPayloadWithoutCopying) {
    Bytes stream;
    append_frame(stream, payload(3, 'a'));
    append_frame(stream, payload(2, 'x'));  // a second frame after it is left alone

    const auto frame = next_frame(stream);
    ASSERT_TRUE(frame.has_value());
    EXPECT_EQ(frame->wire_size, 5u);
    EXPECT_EQ(frame->payload.data(), stream.data() + 2);  // a view into the buffer
    EXPECT_EQ(Bytes(frame->payload.begin(), frame->payload.end()), payload(3, 'a'));
}

TEST(NextFrame, ZeroLengthFrame) {
    const Bytes stream = {std::byte{0x00}, std::byte{0x00}};
    const auto frame = next_frame(stream);
    ASSERT_TRUE(frame.has_value());
    EXPECT_TRUE(frame->payload.empty());
    EXPECT_EQ(frame->wire_size, 2u);
}

TEST(NextFrame, MaximumLengthFrame) {
    Bytes stream;
    append_frame(stream, payload(65'535, 1));
    const auto frame = next_frame(stream);
    ASSERT_TRUE(frame.has_value());
    EXPECT_EQ(frame->payload.size(), 65'535u);
    EXPECT_EQ(frame->wire_size, 65'537u);
    EXPECT_FALSE(next_frame(std::span(stream).first(65'536)).has_value());  // one byte short
}

// ---- next_frame + FileReader ----------------------------------------------------------------

TEST(Framing, FramesSplitAcrossSevenByteReads) {
    const auto bodies = sample_payloads();
    TempFile file(stream_of(bodies));
    FileReader reader(file.path(), 7);

    const Drained got = drain(reader);

    EXPECT_EQ(got.payloads, bodies);
    EXPECT_TRUE(got.leftover.empty());
}

// The largest possible frame, arriving in small reads, still fits (FileReader::kMaxTail).
TEST(Framing, MaximumLengthFrameAcrossManyReads) {
    const std::vector<Bytes> bodies = {payload(10, 1), payload(65'535, 2), payload(5, 3)};
    TempFile file(stream_of(bodies));
    FileReader reader(file.path(), 1000);

    EXPECT_EQ(drain(reader).payloads, bodies);
}

TEST(Framing, TruncatedPayloadIsLeftOverNotMisread) {
    const auto bodies = sample_payloads();
    Bytes stream = stream_of(bodies);
    // Drop the last frame (2 + 1 bytes) and the last 100 bytes of the 300-byte frame before it:
    // the input now ends in the middle of a payload.
    stream.resize(stream.size() - 3 - 100);
    TempFile file(stream);
    FileReader reader(file.path(), 7);

    const Drained got = drain(reader);

    const std::vector<Bytes> complete(bodies.begin(), bodies.end() - 2);
    EXPECT_EQ(got.payloads, complete);
    EXPECT_EQ(got.leftover.size(), 2u + 200u);  // its length prefix and 200 of 300 bytes
    EXPECT_FALSE(next_frame(got.leftover).has_value());
}

TEST(Framing, TruncatedInsideLengthPrefix) {
    const auto bodies = sample_payloads();
    Bytes stream = stream_of(bodies);
    stream.push_back(std::byte{0x00});  // half of a next length prefix
    TempFile file(stream);
    FileReader reader(file.path(), 7);

    const Drained got = drain(reader);

    EXPECT_EQ(got.payloads, bodies);
    EXPECT_EQ(got.leftover, (Bytes{std::byte{0x00}}));
}

}  // namespace
