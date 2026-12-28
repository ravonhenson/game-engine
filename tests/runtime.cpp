#include "engine/runtime.h"

#include <array>
#include <iostream>
#include <string>

using namespace engine::runtime;
using namespace std::chrono_literals;

#define CHECK(...)                                                              \
    do {                                                                        \
        if (!(__VA_ARGS__)) {                                                   \
            std::cerr << "runtime line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                           \
        }                                                                       \
    } while (false)

namespace {
// Drive a complete interactive session with a fixed, synthetic frame interval.
struct Script {
    static constexpr std::array commands{
        Command::advance, Command::single_step, Command::advance, Command::toggle_pause,
        Command::advance, Command::restart,     Command::advance, Command::quit};
    static constexpr std::array expected{0u, 1u, 1u, 1u, 3u, 0u, 2u};
    unsigned frame{}, tick{};
    Command input(Elapsed) {
        const auto action = commands.at(frame);
        if (action == Command::restart) tick = 0;
        return action;
    }
    void step() { ++tick; }
    Result present(const Frame& sample) {
        if (sample.index != frame || tick != expected.at(frame) ||
            sample.batch.paused != (frame < 3))
            return Result::failed;
        ++frame;
        return Result::next;
    }
};

struct Session {
    std::string& trace;
    Result result;
    explicit Session(std::string& trace, Result result) : trace(trace), result(result) {
        trace += "start ";
    }
    ~Session() { trace += "end"; }
    Command input(Elapsed) {
        trace += "poll ";
        return result == Result::closed ? Command::quit : Command::advance;
    }
    void step() { trace += "tick "; }
    Result present(Frame frame) {
        if (frame.index || frame.elapsed != 40ms || frame.batch.steps != 2)
            throw std::logic_error("wrong frame");
        trace += "show ";
        if (result == Result::next) throw std::runtime_error("interrupted");
        return result;
    }
};
}  // namespace

int main() {
    for (auto settings : {Settings{0, 1}, Settings{60, 0}, Settings{1'000'000'001, 1}}) {
        try {
            FixedStep clock(settings);
            return 1;
        } catch (const std::invalid_argument&) {
        }
    }
    FixedStep clock({60, 3});
    CHECK(clock.advance(-1ns).steps == 0);
    CHECK(clock.advance(16'666'666ns).steps == 0);
    CHECK(clock.advance(1ns).steps == 1);
    auto late = clock.advance(1s);
    CHECK(late.steps == 3 && late.dropped == 57 && late.alpha < .000001);
    CHECK(clock.advance(0ns).steps == 0);
    auto pause = clock.advance(1s, Command::toggle_pause);
    CHECK(pause.paused && !pause.steps && !pause.dropped);
    CHECK(clock.advance(100s).steps == 0);
    auto single = clock.advance(1s, Command::single_step);
    CHECK(single.paused && single.steps == 1 && single.alpha == 0);
    auto resume = clock.advance(5s, Command::toggle_pause);
    CHECK(!resume.paused && !resume.steps);
    CHECK(clock.advance(25ms).alpha == .5);
    auto restart = clock.advance(1s, Command::restart);
    CHECK(!restart.paused && !restart.steps && restart.alpha == 0);
    CHECK(clock.advance(Elapsed::max()).steps == 3);
    FixedStep paused({60, 6, true});
    CHECK(paused.advance(1s).steps == 0);
    CHECK(paused.advance(0ns, Command::restart).steps == 0);
    CHECK(paused.advance(1s).steps == 6);
    FixedStep paced({60, 3});
    unsigned ticks = 0;
    for (int i = 0; i < 10000; ++i)
        ticks += paced.advance(1ms).steps;
    CHECK(ticks == 600);
    CHECK(run(
              {60, 3, true}, [] { return Script{}; }, [t = 0ms]() mutable { return t += 40ms; }) ==
          Result::closed);
    for (auto result : {Result::closed, Result::complete, Result::failed, Result::next}) {
        std::string trace;
        auto now         = [t = 0ms]() mutable { return t += 40ms; };
        bool interrupted = false;
        try {
            auto exit = run({60, 3}, [&] { return Session(trace, result); }, now);
            CHECK(exit == result);
        } catch (const std::runtime_error&) {
            interrupted = true;
        }
        CHECK(interrupted == (result == Result::next));
        CHECK(trace ==
              (result == Result::closed ? "start poll end" : "start poll tick tick show end"));
    }
}
