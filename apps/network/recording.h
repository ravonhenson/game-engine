#pragma once
#include <chrono>
#include <iostream>
#include <thread>

#include "siege/replay.h"
#include "siege/snapshot_history.h"
#include "usage.h"

namespace experiment {
// Decode and verify BREACH1 before starting any timers or accepting clients.
// Only the replication control needs to retain every published snapshot.
struct Recording {
    struct Frame {
        std::vector<siege::Movement> commands;
        std::uint64_t checksum;
        siege::PublishedSnapshot snapshot;
    };
    unsigned players{};
    std::vector<Frame> frames;

    void load(const std::string& path, bool snapshots) {
        std::ifstream in(path);
        siege::Replay replay(in);
        players = replay.players();
        siege::World world(players);
        while (world.tick() < replay.ticks()) {
            const auto checksum = replay.advance(world);
            const auto batch    = replay.inputs();
            frames.push_back(
                {{batch.begin(), batch.end()}, checksum, snapshots ? world.snapshot() : nullptr});
        }
    }
};

// Both timed simulation paths publish into the same bounded history.
class Simulation {
public:
    explicit Simulation(unsigned players) : world_(players) {
        if (!history_.capture(world_)) throw std::logic_error("missing spawn state");
    }
    siege::PublishedSnapshot advance(std::span<const siege::Movement> commands) {
        if (!world_.step(commands) || !history_.capture(world_))
            throw std::logic_error("invalid simulation tick");
        return history_.latest();
    }

private:
    siege::World world_;
    siege::SnapshotHistory history_;
};

inline int simulate(const Recording& recording, const std::string& trace) {
    struct Sample {
        Time cutoff, started, published;
    };
    std::vector<Sample> samples;
    samples.reserve(recording.frames.size());
    Simulation simulation(recording.players);
    const Usage start;
    for (const auto& frame : recording.frames) {
        const auto due = cutoff(start.wall, samples.size() + 1);
        const auto at  = now();
        if (at < due) std::this_thread::sleep_for(std::chrono::microseconds(due - at));
        const auto begin = now();
        const auto state = simulation.advance(frame.commands);
        samples.push_back({due, begin, now()});
        if (siege::state_checksum(state->tick, state->players) != frame.checksum)
            throw std::logic_error("simulation diverged at tick " + std::to_string(state->tick));
    }
    const auto usage = Usage().since(start);
    if (!trace.empty()) {
        auto out = output(trace);
        out << "tick,cutoff_us,started_us,published_us\n";
        Tick tick = 0;
        for (auto s : samples)
            out << ++tick << ',' << s.cutoff << ',' << s.started << ',' << s.published << '\n';
        out.close();
    }
    std::cout << "simulation players=" << recording.players << " ticks=" << samples.size()
              << " checksum=" << recording.frames.back().checksum << usage << '\n';
    return 0;
}
}  // namespace experiment
