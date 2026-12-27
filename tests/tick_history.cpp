#include "engine/tick_history.h"

#include <iostream>
#include <limits>
#include <memory>

#define CHECK(...)                                                                        \
    do {                                                                                  \
        if (!(__VA_ARGS__)) {                                                             \
            std::cerr << "History failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                                     \
        }                                                                                 \
    } while (false)

int main() {
    using engine::TickHistory;
    TickHistory<int, 3> history;
    CHECK(!history.latest() && !history.find(0) && history.size() == 0);
    CHECK(history.store(0, 42));
    CHECK(!history.store(0, 43) && !history.store(3, 44));
    CHECK(history.size() == 1 && history.latest() && *history.latest() == 42);
    CHECK(!history.find(3));
    CHECK(history.store(1, 10) && history.store(2, 20));
    CHECK(!history.store(1, 11) && !history.store(5, 55));
    CHECK(history.find(0) && *history.find(0) == 42);
    CHECK(history.find(1) && *history.find(1) == 10);

    // Reuse every slot many times. Both expired and future ticks alias live slots.
    for (int t = 3; t < 100; ++t) {
        CHECK(history.store(t, 10 * t));
        CHECK(history.size() == history.capacity() && history.latest() == history.find(t));
        CHECK(!history.find(t - 3) && !history.find(t + 3));
        for (int i = t - 2; i <= t; ++i)
            CHECK(history.find(i) && *history.find(i) == 10 * i);
    }

    history.clear();
    CHECK(!history.latest() && !history.find(99) && history.size() == 0);
    constexpr auto last = std::numeric_limits<std::uint64_t>::max();
    CHECK(history.store(last - 1, 1) && history.store(last, 2));
    CHECK(!history.store(0, 3));
    CHECK(history.latest() && *history.latest() == 2 && !history.find(0));

    TickHistory<std::unique_ptr<int>, 1> single;
    CHECK(single.store(7, std::make_unique<int>(7)));
    CHECK(single.store(8, std::make_unique<int>(8)));
    CHECK(!single.find(7) && single.latest() && **single.latest() == 8);
}
