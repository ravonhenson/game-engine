#include <chrono>
#include <iostream>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>

#include "engine/profile.h"
#include "engine/world.h"
#include "layouts.h"
#include "siege/breach.h"

namespace bench {
using engine::profile::Clock;
constexpr unsigned warmup = 60, trials = 8;

// Record resolved movement once. The timed systems never run the agents or collision solver.
struct Trace {
    struct Frame {
        std::vector<Vec> velocity, position;
    };
    engine::EntityPool pool;
    std::vector<Entity> entities;
    std::vector<State> initial;
    std::vector<Frame> frames;
    unsigned count, seed;
    std::uint64_t checksum;

    Trace(unsigned n, unsigned ticks, unsigned seed) : frames(ticks), count(n), seed(seed) {
        siege::World world(n);
        siege::Breach agents(seed);
        std::vector<Vec> previous;
        for (auto p : world.players()) {
            // Both input paths use the same dense, slot-indexed array.
            const Entity e = pool.create();
            if (e.index != p.id - 1) throw std::runtime_error("expected consecutive slots");
            entities.push_back(e);
            initial.push_back({{p.x, p.z}, {}, 0});
            previous.push_back({p.x, p.z});
        }
        for (auto& frame : frames) {
            if (!world.step(agents.commands(world))) throw std::runtime_error("invalid input");
            frame.velocity.reserve(n);
            frame.position.reserve(n);
            for (auto p : world.players()) {
                auto& before = previous[p.id - 1];
                frame.velocity.push_back({p.x - before.x, p.z - before.z});
                frame.position.push_back({p.x, p.z});
                before = {p.x, p.z};
            }
        }
        checksum = world.checksum();
    }
};

struct Workload {
    const Trace& trace;
    unsigned marked, flips;
    bool gather;
    std::vector<State> initial;
    std::vector<std::uint32_t> expected_effects;
    std::vector<std::vector<Entity>> changes;

    Workload(const Trace& trace, bool mixed, unsigned flips, bool gather)
        : trace(trace),
          marked(mixed ? trace.count / 2 : 0),
          flips(flips),
          gather(gather),
          initial(trace.initial),
          changes(trace.frames.size()) {
        if (flips % 2 || flips > 2 * marked) throw std::invalid_argument("invalid toggle count");
        // Each pair has exactly one effect. Toggling both keeps the population
        // balanced, with at most one extra row during a migration.
        auto order = trace.entities;
        std::mt19937 rng(trace.seed);
        for (unsigned i = 0; i < trace.count; ++i)
            std::swap(order[i], order[i + rng() % (trace.count - i)]);
        std::vector<unsigned> pairs(marked);
        std::iota(pairs.begin(), pairs.end(), 0u);
        for (unsigned i : pairs)
            initial[order[2 * i].index].effect = 1;
        for (auto& batch : changes) {
            batch.reserve(flips);
            for (unsigned i = 0; i < flips / 2; ++i) {
                std::swap(pairs[i], pairs[i + rng() % (marked - i)]);
                batch.push_back(order[2 * pairs[i]]);
                batch.push_back(order[2 * pairs[i] + 1]);
            }
        }
    }
};

struct Sample {
    double changes, writes, movement, total;
};

// Check the engine against the same oracle as the two typed experiments.
// Keep the original timing series separate from this correctness pass.
class EngineStorage {
    struct Position {
        Vec value;
    };
    struct Velocity {
        Vec value;
    };
    struct Effect {
        std::uint32_t stamp;
    };
    engine::World world;

public:
    EngineStorage(unsigned, unsigned) {}
    void add(Entity expected, State s) {
        auto e = world.create(Position{s.position}, Velocity{s.velocity});
        if (e != expected) throw std::runtime_error("unexpected slot assignment");
        if (s.effect) world.set(e, Effect{s.effect});
    }
    State read(Entity e) const {
        const auto* position = world.get<Position>(e);
        const auto* velocity = world.get<Velocity>(e);
        const auto* effect   = world.get<Effect>(e);
        if (!position || !velocity) throw std::runtime_error("lost movement components");
        return {position->value, velocity->value, effect ? effect->stamp : 0};
    }
    void toggle(Entity e, std::uint32_t tick) {
        if (world.get<Effect>(e))
            world.remove<Effect>(e);
        else
            world.set(e, Effect{tick});
    }
    void set_velocity(Entity e, Vec v) { world.get<Velocity>(e)->value = v; }
    void gather(std::span<const Vec> input) {
        world.each<Velocity>([&](Entity e, Velocity& v) { v.value = input[e.index]; });
    }
    void move() {
        world.each<Position, const Velocity>(
            [](Entity, Position& p, const Velocity& v) { integrate(p.value, v.value); });
    }
};

template <typename Layout>
Sample step(Layout& store, const Workload& work, unsigned tick) {
    const auto& trace    = work.trace;
    const auto& velocity = trace.frames[tick].velocity;
    const auto start     = Clock::now();
    for (auto e : work.changes[tick])
        store.toggle(e, tick + 2);
    const auto changed = Clock::now();
    if (work.gather)
        store.gather(velocity);
    else
        for (auto e : trace.entities)
            store.set_velocity(e, velocity[e.index]);
    const auto written = Clock::now();
    store.move();
    const auto end = Clock::now();
    using Ns       = std::chrono::duration<double, std::nano>;
    return {Ns(changed - start).count(), Ns(written - changed).count(), Ns(end - written).count(),
            Ns(end - start).count()};
}

template <typename Layout>
void check(Layout& store, const Workload& work, unsigned tick) {
    const auto& frame = work.trace.frames[tick];
    for (auto e : work.trace.entities) {
        const State expected{frame.position[e.index], frame.velocity[e.index],
                             work.expected_effects[e.index]};
        if (store.read(e) != expected)
            throw std::runtime_error("state mismatch at tick " + std::to_string(tick + 1) +
                                     " entity " + std::to_string(e.index));
    }
}

template <typename Layout>
void verify(Workload& work) {
    Layout store(work.trace.count, work.marked);
    for (auto e : work.trace.entities)
        store.add(e, work.initial[e.index]);
    work.expected_effects.resize(work.initial.size());
    for (auto e : work.trace.entities)
        work.expected_effects[e.index] = work.initial[e.index].effect;
    for (unsigned t = 0; t < work.trace.frames.size(); ++t) {
        for (auto e : work.changes[t]) {
            auto& stamp = work.expected_effects[e.index];
            stamp       = stamp ? 0 : t + 2;
        }
        step(store, work, t);
        check(store, work, t);
    }
}

template <typename Layout>
void measure(const Workload& work, std::string_view name, unsigned trial) {
    const auto& trace = work.trace;
    Layout store(trace.count, work.marked);
    for (auto e : trace.entities)
        store.add(e, work.initial[e.index]);
    std::vector<Sample> samples;
    samples.reserve(trace.frames.size() - warmup);
    for (unsigned t = 0; t < trace.frames.size(); ++t) {
        const auto sample = step(store, work, t);
        if (t >= warmup) samples.push_back(sample);
    }
    check(store, work, trace.frames.size() - 1);
    auto percentile = [&](double Sample::* field, unsigned p) {
        const auto rank = (samples.size() * p + 99) / 100;
        std::ranges::sort(samples, {}, field);
        return samples[rank - 1].*field;
    };
    std::cout << trace.count << ',' << trace.seed << ',' << trace.checksum << ',' << work.marked
              << ',' << work.flips << ',' << (work.gather ? "gather" : "scatter") << ',' << name
              << ',' << trial << ',' << store.bytes() << ',' << samples.size() << ','
              << percentile(&Sample::changes, 50) << ',' << percentile(&Sample::writes, 50) << ','
              << percentile(&Sample::movement, 50) << ',' << percentile(&Sample::total, 50) << ','
              << percentile(&Sample::total, 95) << ',' << percentile(&Sample::total, 99) << '\n';
}

void compare(const Trace& trace, bool mixed, unsigned flips, bool check_only) {
    for (bool gather : {false, true}) {
        Workload work(trace, mixed, flips, gather);
        verify<Sparse>(work);
        verify<Archetypes>(work);
        if (check_only) {
            verify<EngineStorage>(work);
            continue;
        }
        for (unsigned trial = 1; trial <= trials; ++trial) {
            if (trial % 2) measure<Sparse>(work, "sparse", trial);
            measure<Archetypes>(work, "archetype", trial);
            if (!(trial % 2)) measure<Sparse>(work, "sparse", trial);
        }
    }
}
}  // namespace bench

int main(int argc, char** argv) {
    using namespace bench;
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--check") {
            // Include exact chunk boundaries, partial last chunks and full turnover.
            for (unsigned n : {2, 1170, 1364, 2048}) {
                Trace trace(n, 32, 37);
                compare(trace, false, 0, true);
                compare(trace, true, std::min(8u, n), true);
                compare(trace, true, n, true);
            }
            return 0;
        }
        const bool verify_only = argc == 2 && std::string_view(argv[1]) == "--verify";
        if (argc != 1 && !verify_only) {
            std::cerr << "Usage: ecs_bench [--check | --verify]\n";
            return 2;
        }
        if (!verify_only)
            std::cout
                << "players,seed,world_checksum,initial_effects,toggles,input,layout,trial,bytes,"
                   "samples,changes_p50_ns,writes_p50_ns,movement_p50_ns,p50_ns,p95_ns,p99_ns\n";
        compare(Trace(256, 1200, 37), false, 0, verify_only);
        Trace large(8192, 720, 2026);
        compare(large, false, 0, verify_only);
        for (unsigned flips : {0, 8, 82, 820, 4096})
            compare(large, true, flips, verify_only);
        if (verify_only) std::cout << "Verified all three layouts for both input orders.\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
