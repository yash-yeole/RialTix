#pragma once

// rialtix::test::ItchStream: builds a framed ITCH 5.0 stream by hand for replay-level tests.
// Field offsets are tested on literal bytes in parser_test.cpp, so this builder uses the spec
// constants. Every message gets the next timestamp, starting just after 09:30.

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "itch/messages.hpp"

namespace rialtix::test {

namespace spec = rialtix::itch::spec;

class ItchStream {
public:
    using Bytes = std::vector<std::byte>;

    static constexpr std::uint64_t kFirstTimestamp = 34'200'000'000'001;  // 09:30 + 1 ns

    ItchStream& system(char code) {
        Bytes m = start(spec::SystemEvent::kType, spec::SystemEvent::kLength, 0);
        m[spec::SystemEvent::kEventCode] = static_cast<std::byte>(code);
        return finish(m);
    }
    ItchStream& directory(std::uint16_t locate, std::string_view symbol) {
        Bytes m = start(spec::StockDirectory::kType, spec::StockDirectory::kLength, locate);
        for (std::size_t i = 0; i < 8; ++i) {
            m[spec::StockDirectory::kStock + i] =
                static_cast<std::byte>(i < symbol.size() ? symbol[i] : ' ');
        }
        return finish(m);
    }
    ItchStream& add(std::uint16_t locate, std::uint64_t id, char side, std::uint32_t qty,
                    std::uint32_t price) {
        Bytes m = start(spec::AddOrder::kType, spec::AddOrder::kLength, locate);
        put(m, spec::AddOrder::kOrderRef, id, 8);
        m[spec::AddOrder::kSide] = static_cast<std::byte>(side);
        put(m, spec::AddOrder::kShares, qty, 4);
        put(m, spec::AddOrder::kPrice, price, 4);
        return finish(m);
    }
    ItchStream& execute(std::uint16_t locate, std::uint64_t id, std::uint32_t qty) {
        Bytes m = start(spec::OrderExecuted::kType, spec::OrderExecuted::kLength, locate);
        put(m, spec::OrderExecuted::kOrderRef, id, 8);
        put(m, spec::OrderExecuted::kExecuted, qty, 4);
        return finish(m);
    }
    ItchStream& cancel(std::uint16_t locate, std::uint64_t id, std::uint32_t qty) {
        Bytes m = start(spec::OrderCancel::kType, spec::OrderCancel::kLength, locate);
        put(m, spec::OrderCancel::kOrderRef, id, 8);
        put(m, spec::OrderCancel::kCancelled, qty, 4);
        return finish(m);
    }
    ItchStream& remove(std::uint16_t locate, std::uint64_t id) {
        Bytes m = start(spec::OrderDelete::kType, spec::OrderDelete::kLength, locate);
        put(m, spec::OrderDelete::kOrderRef, id, 8);
        return finish(m);
    }
    ItchStream& replace(std::uint16_t locate, std::uint64_t old_id, std::uint64_t new_id,
                        std::uint32_t qty, std::uint32_t price) {
        Bytes m = start(spec::OrderReplace::kType, spec::OrderReplace::kLength, locate);
        put(m, spec::OrderReplace::kOriginalRef, old_id, 8);
        put(m, spec::OrderReplace::kNewRef, new_id, 8);
        put(m, spec::OrderReplace::kShares, qty, 4);
        put(m, spec::OrderReplace::kPrice, price, 4);
        return finish(m);
    }
    // A counted-only message of the right length with a zero body (e.g. 'H', 25 bytes).
    ItchStream& counted_only(char type, std::size_t length, std::uint16_t locate) {
        return finish(start(type, length, locate));
    }
    // Any payload, framed as it is (for rejected frames). It takes no timestamp.
    ItchStream& raw(const Bytes& payload) { return finish(payload); }
    // The first bytes of a frame and nothing more: a truncated tail.
    ItchStream& cut(std::size_t n) {
        const Bytes prefix = {std::byte{0x00}, std::byte{0x13}, std::byte{'D'}, std::byte{0x00}};
        bytes_.insert(bytes_.end(), prefix.begin(),
                      prefix.begin() + static_cast<std::ptrdiff_t>(n));
        return *this;
    }

    const Bytes& bytes() const { return bytes_; }
    std::uint64_t frames() const { return frames_; }
    // The timestamp given to the most recent message built with a header.
    std::uint64_t last_timestamp() const { return timestamp_; }

private:
    static void put(Bytes& m, std::size_t offset, std::uint64_t value, std::size_t size) {
        for (std::size_t i = 0; i < size; ++i) {
            m[offset + i] = static_cast<std::byte>((value >> (8 * (size - 1 - i))) & 0xff);
        }
    }
    Bytes start(char type, std::size_t length, std::uint16_t locate) {
        Bytes m(length, std::byte{0});
        m[spec::kTypeOffset] = static_cast<std::byte>(type);
        put(m, spec::kLocateOffset, locate, 2);
        put(m, spec::kTimestampOffset, ++timestamp_, spec::kTimestampSize);
        return m;
    }
    ItchStream& finish(const Bytes& payload) {
        bytes_.push_back(static_cast<std::byte>(payload.size() >> 8));
        bytes_.push_back(static_cast<std::byte>(payload.size() & 0xff));
        bytes_.insert(bytes_.end(), payload.begin(), payload.end());
        ++frames_;
        return *this;
    }

    Bytes bytes_;
    std::uint64_t frames_ = 0;
    std::uint64_t timestamp_ = kFirstTimestamp - 1;
};

}  // namespace rialtix::test
