#pragma once

// Big-endian integer loads (docs/DESIGN.md §6, decision 2). ITCH sends every integer most
// significant byte first; x86 stores them least significant first, so each field must be
// byte-reversed on the way in.
//
// The value is assembled from single bytes with shifts. The buffer is never cast to an integer
// pointer, which would be undefined behaviour twice over: ITCH fields sit at arbitrary offsets
// (unaligned), and reading bytes through an integer pointer breaks the aliasing rules.
//
// N is the number of bytes on the wire and may be smaller than sizeof(T): ITCH timestamps are
// 6 bytes, read as load_be<std::uint64_t, 6>.
//
// Generated code (x86-64, checked 2026-12-15 with GCC 13.3 and Clang 18.1, at -O2 and -O3):
//   load_be<uint16_t>     movzx + rol 8        (2 instructions)
//   load_be<uint32_t>     mov + bswap          (2)
//   load_be<uint64_t>     mov + bswap          (2)
//   load_be<uint64_t, 6>  GCC: 2-byte + 4-byte loads, rol + bswap, shift, or (9 instructions)
//                         Clang: merges the halves back into 6 byte loads (16 instructions,
//                         branch-free); acceptable, as GCC is the benchmark compiler
// Why it is written this way: a plain `for` loop over the bytes gives the same results, but
// GCC 13 compiles it to a byte-at-a-time loop at -O2 and to 8 separate byte loads at -O3, never
// to bswap. A fold expression spells out every byte's shift, which both compilers recognise as
// a byte swap. No instruction loads exactly 6 bytes, and reading 8 could run past the end of a
// 12-byte message, so N = 6 is split into a 2-byte and a 4-byte load.

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace rialtix::core {

namespace detail {

// (byte0 << 8*(N-1)) | (byte1 << 8*(N-2)) | ... | byteN-1, written out by the compiler.
template <class T, std::size_t N, std::size_t... I>
constexpr T load_be_bytes(const std::byte* p, std::index_sequence<I...>) noexcept {
    return static_cast<T>(((static_cast<T>(std::to_integer<T>(p[I])) << (8 * (N - 1 - I))) | ...));
}

}  // namespace detail

template <std::unsigned_integral T, std::size_t N = sizeof(T)>
    requires(N >= 1 && N <= sizeof(T))
[[nodiscard]] constexpr T load_be(const std::byte* p) noexcept {
    if constexpr (N == 6) {
        const std::uint64_t high = load_be<std::uint16_t>(p);
        const std::uint64_t low = load_be<std::uint32_t>(p + 2);
        return static_cast<T>((high << 32) | low);
    } else {
        return detail::load_be_bytes<T, N>(p, std::make_index_sequence<N>{});
    }
}

}  // namespace rialtix::core
