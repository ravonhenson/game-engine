#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <stdexcept>

namespace engine::runtime {
using Elapsed = std::chrono::nanoseconds;

struct Settings {
    unsigned tick_rate;
    unsigned max_steps;  // Limit catch-up work in one interactive frame.
    bool paused = false;
};

enum class Command { advance, toggle_pause, single_step, restart, quit };
enum class Result { next, closed, complete, failed };

struct Batch {
    unsigned steps        = 0;
    std::uint64_t dropped = 0;
    double alpha          = 0;  // Fraction of one simulation interval remaining.
    bool paused           = false;
};

// Interactive pacing only. A server or offline replay owns its exact tick sequence.
class FixedStep {
public:
    explicit FixedStep(Settings settings) : settings_(settings) {
        if (!settings.tick_rate || settings.tick_rate > units || !settings.max_steps)
            throw std::invalid_argument("Invalid fixed-step settings");
    }

    bool paused() const { return settings_.paused; }

    [[nodiscard]] Batch advance(Elapsed elapsed, Command command = Command::advance) {
        if (command == Command::restart || command == Command::single_step) {
            phase_           = 0;
            settings_.paused = command == Command::single_step;
            return {.steps = settings_.paused ? 1u : 0u, .paused = settings_.paused};
        }
        if (command == Command::toggle_pause) settings_.paused = !settings_.paused;
        // A resume never charges the simulation for time spent paused.
        std::uint64_t due = 0;
        if (!settings_.paused && command == Command::advance && elapsed.count() > 0) {
            // Accumulate fractional ticks exactly, even at rates such as 60 Hz.
            const auto ns = static_cast<std::uint64_t>(elapsed.count());
            phase_ += (ns % units) * settings_.tick_rate;
            due = (ns / units) * settings_.tick_rate + phase_ / units;
            phase_ %= units;
        }
        const auto steps = std::min<std::uint64_t>(due, settings_.max_steps);
        return {static_cast<unsigned>(steps), due - steps, double(phase_) / units,
                settings_.paused};
    }

private:
    static constexpr std::uint64_t units = 1'000'000'000;
    Settings settings_;
    std::uint64_t phase_{};
};

struct Frame {
    std::uint64_t index;
    Elapsed elapsed;
    Batch batch;
};

// Start constructs an owning session before timing begins. Its destructor runs on
// close, completion, failure and exception. The application owns I/O and controls.
template <class Start, class Now = decltype(&std::chrono::steady_clock::now)>
[[nodiscard]] Result run(Settings settings, Start start, Now now = std::chrono::steady_clock::now) {
    FixedStep clock(settings);
    auto session  = start();
    auto previous = now();
    for (std::uint64_t index = 0;; ++index) {
        const auto current = now();
        const auto elapsed =
            std::max(Elapsed::zero(), std::chrono::duration_cast<Elapsed>(current - previous));
        previous              = current;
        const Command command = session.input(elapsed);
        if (command == Command::quit) return Result::closed;
        const auto batch = clock.advance(elapsed, command);
        for (unsigned i = 0; i < batch.steps; ++i)
            session.step();
        const auto result = session.present(Frame{index, elapsed, batch});
        if (result != Result::next) return result;
    }
}
}  // namespace engine::runtime
