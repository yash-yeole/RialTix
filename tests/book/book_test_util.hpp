#pragma once

// Helpers shared by the book test files. Everything is inline: the gtest printers must be
// identical in every test file, or gtest's printing templates would break the one-definition
// rule.

#include <cstdint>
#include <ostream>

#include "book/order_book.hpp"

namespace rialtix::book {

// Readable gtest failure messages (found by ADL, so they live in the types' namespace).
inline void PrintTo(BookResult result, std::ostream* os) {
    *os << to_string(result);
}

inline void PrintTo(const LevelView& level, std::ostream* os) {
    *os << "{price " << level.price << ", qty " << level.qty << ", orders " << level.orders << "}";
}

}  // namespace rialtix::book

namespace rialtix::book_test {

inline book::LevelView level(core::Price price, std::uint64_t qty, std::uint32_t orders) {
    return book::LevelView{.price = price, .qty = qty, .orders = orders};
}

}  // namespace rialtix::book_test
