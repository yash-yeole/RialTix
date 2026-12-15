// Seeded randomized test: long mixed sequences of operations, checked after every step against
// a deliberately naive model of the book. Hand-written scenarios only test what someone thought
// of; this explores orderings nobody wrote down, including a steady trickle of anomalies.
//
// The model is a plain map of live orders, id -> {side, price, remaining qty, arrival number}.
// It has no levels, queues or iterators, so it cannot share a bug with a real book. Levels and
// queues are recomputed from it by brute force when comparing.
//
// On failure, the seed and step are printed; rerunning with that seed replays the exact
// sequence. Typed like the scenario suite, so OrderBookV2 runs it too (task 21).

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "book/order_book.hpp"
#include "book/order_book_v1.hpp"
#include "book_test_util.hpp"

namespace {

using rialtix::book::BookResult;
using rialtix::book::LevelView;
using rialtix::book::TopOfBook;
using rialtix::core::OrderId;
using rialtix::core::Price;
using rialtix::core::Qty;
using rialtix::core::Side;

class Model {
public:
    BookResult add(OrderId id, Side side, Price price, Qty qty) {
        if (orders_.contains(id)) {
            return BookResult::DuplicateOrder;
        }
        if (qty == 0) {
            return BookResult::ZeroQuantity;
        }
        orders_[id] = Order{side, price, qty, next_arrival_++};
        return BookResult::Ok;
    }

    BookResult reduce(OrderId id, Qty qty) {  // execute and cancel have the same rules
        const auto it = orders_.find(id);
        if (it == orders_.end()) {
            return BookResult::UnknownOrder;
        }
        if (qty == 0) {
            return BookResult::ZeroQuantity;
        }
        if (qty > it->second.qty) {
            return BookResult::Overfill;
        }
        it->second.qty -= qty;
        if (it->second.qty == 0) {
            orders_.erase(it);
        }
        return BookResult::Ok;
    }

    BookResult remove(OrderId id) {
        return orders_.erase(id) == 1 ? BookResult::Ok : BookResult::UnknownOrder;
    }

    BookResult replace(OrderId old_id, OrderId new_id, Price price, Qty qty) {
        const auto it = orders_.find(old_id);
        if (it == orders_.end()) {
            return BookResult::UnknownOrder;
        }
        if (new_id != old_id && orders_.contains(new_id)) {
            return BookResult::DuplicateOrder;
        }
        if (qty == 0) {
            return BookResult::ZeroQuantity;
        }
        const Side side = it->second.side;
        orders_.erase(it);
        orders_[new_id] = Order{side, price, qty, next_arrival_++};
        return BookResult::Ok;
    }

    std::size_t order_count() const { return orders_.size(); }

    // All levels of one side, best first.
    std::vector<LevelView> levels(Side side) const {
        std::map<Price, LevelView> by_price;
        for (const auto& [id, order] : orders_) {
            if (order.side != side) {
                continue;
            }
            LevelView& level = by_price[order.price];
            level.price = order.price;
            level.qty += order.qty;
            level.orders += 1;
        }
        std::vector<LevelView> result;
        for (const auto& [price, level] : by_price) {
            result.push_back(level);
        }
        if (side == Side::Buy) {
            std::reverse(result.begin(), result.end());  // highest bid first
        }
        return result;
    }

    TopOfBook top() const {
        TopOfBook result;
        if (const auto bids = levels(Side::Buy); !bids.empty()) {
            result.bid = bids.front();
        }
        if (const auto asks = levels(Side::Sell); !asks.empty()) {
            result.ask = asks.front();
        }
        return result;
    }

    // Ids at one price in arrival order.
    std::vector<OrderId> queue_at(Side side, Price price) const {
        std::vector<std::pair<std::uint64_t, OrderId>> by_arrival;
        for (const auto& [id, order] : orders_) {
            if (order.side == side && order.price == price) {
                by_arrival.emplace_back(order.arrival, id);
            }
        }
        std::sort(by_arrival.begin(), by_arrival.end());
        std::vector<OrderId> ids;
        for (const auto& [arrival, id] : by_arrival) {
            ids.push_back(id);
        }
        return ids;
    }

private:
    struct Order {
        Side side;
        Price price;
        Qty qty;
        std::uint64_t arrival;
    };
    std::map<OrderId, Order> orders_;
    std::uint64_t next_arrival_ = 0;
};

template <class Book>
class OrderBookRandomTest : public ::testing::Test {
protected:
    // Runs `steps` random operations from `seed`, comparing book and model after each one.
    void run(std::uint64_t seed, int steps) {
        Book book;
        Model model;
        std::mt19937_64 rng(seed);
        const auto pick = [&rng](std::uint64_t lo, std::uint64_t hi) {  // inclusive
            return std::uniform_int_distribution<std::uint64_t>(lo, hi)(rng);
        };
        OrderId next_id = 1;

        for (int step = 0; step < steps; ++step) {
            SCOPED_TRACE("seed " + std::to_string(seed) + ", step " + std::to_string(step));

            // Ids: mostly recent ones (live or recently gone), sometimes never used, so that
            // UnknownOrder and DuplicateOrder both occur naturally.
            const auto any_id = [&] { return pick(next_id > 40 ? next_id - 40 : 1, next_id + 2); };
            // Prices cluster around a mid of 100, so levels hold several orders and get emptied.
            const auto price = [&] { return static_cast<Price>(pick(95, 105)); };
            // About 1 in 50 quantities is zero (ZeroQuantity); large ones cause Overfill.
            const auto qty = [&] { return pick(0, 49) == 0 ? Qty{0} : Qty{pick(1, 120)}; };
            const auto side = [&] { return pick(0, 1) == 0 ? Side::Buy : Side::Sell; };

            const std::uint64_t roll = pick(0, 99);
            if (roll < 40) {  // add: usually a fresh id, sometimes an existing one
                const OrderId id = pick(0, 9) == 0 ? any_id() : next_id++;
                const Side s = side();
                const Price p = price();
                const Qty q = qty();
                ASSERT_EQ(book.add(id, s, p, q), model.add(id, s, p, q)) << "add " << id;
            } else if (roll < 60) {
                const OrderId id = any_id();
                const Qty q = qty();
                ASSERT_EQ(book.execute(id, q), model.reduce(id, q)) << "execute " << id;
            } else if (roll < 75) {
                const OrderId id = any_id();
                const Qty q = qty();
                ASSERT_EQ(book.cancel(id, q), model.reduce(id, q)) << "cancel " << id;
            } else if (roll < 85) {
                const OrderId id = any_id();
                ASSERT_EQ(book.remove(id), model.remove(id)) << "remove " << id;
            } else {  // replace: new id usually fresh, sometimes a live or the same one
                const OrderId old_id = any_id();
                const OrderId new_id = pick(0, 9) == 0 ? any_id() : next_id++;
                const Price p = price();
                const Qty q = qty();
                ASSERT_EQ(book.replace(old_id, new_id, p, q), model.replace(old_id, new_id, p, q))
                    << "replace " << old_id << " -> " << new_id;
            }

            ASSERT_EQ(book.check_invariants(), "");
            ASSERT_EQ(book.order_count(), model.order_count());
            ASSERT_EQ(book.top(), model.top());
            if (step % 25 == 0) {
                expect_same_levels_and_queues(book, model);
            }
        }
        expect_same_levels_and_queues(book, model);
    }

private:
    static void expect_same_levels_and_queues(const Book& book, const Model& model) {
        for (const Side s : {Side::Buy, Side::Sell}) {
            std::vector<LevelView> levels(1000);
            levels.resize(book.depth(s, levels));
            ASSERT_EQ(levels, model.levels(s));
            for (const LevelView& l : levels) {
                ASSERT_EQ(book.queue_at(s, l.price), model.queue_at(s, l.price))
                    << "queue at price " << l.price;
            }
        }
    }
};

using Books = ::testing::Types<rialtix::book::OrderBookV1>;
TYPED_TEST_SUITE(OrderBookRandomTest, Books);

// Steps per seed. The default keeps the sanitizer Debug build at a few seconds; for a deep run,
// set RIALTIX_RANDOM_STEPS (e.g. 20000) before ctest. Release runs ~40x faster than Debug.
int steps_per_seed() {
    if (const char* env = std::getenv("RIALTIX_RANDOM_STEPS"); env != nullptr) {
        const int steps = std::atoi(env);
        if (steps > 0) {
            return steps;
        }
    }
    return 800;
}

TYPED_TEST(OrderBookRandomTest, MatchesNaiveModelOverManySeeds) {
    const int steps = steps_per_seed();
    for (std::uint64_t seed = 1; seed <= 5; ++seed) {
        this->run(seed, steps);
        if (this->HasFatalFailure()) {
            return;  // the trace already names the failing seed and step
        }
    }
}

}  // namespace
