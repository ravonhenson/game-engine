#pragma once

#include <chrono>
#include <cstdint>
#include <thread>

// Wall-clock pacing belongs to the application. Late ticks run without sleeping.
template <unsigned Hz>
class TickPacer {
    using Clock              = std::chrono::steady_clock;
    using Tick               = std::chrono::duration<std::int64_t, std::ratio<1, Hz>>;
    Clock::time_point start_ = Clock::now();

public:
    void wait(std::uint64_t tick) const {
        std::this_thread::sleep_until(start_ +
                                      std::chrono::duration_cast<Clock::duration>(Tick(tick)));
    }
};
