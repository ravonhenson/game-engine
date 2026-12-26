#include <array>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "engine/collision.h"
#include "engine/world.h"
#include "pacing.h"

namespace {
using engine::Entity;
using engine::PointXZ;

struct Log {};
struct Cutting {
    int remaining;
};
struct Bundle {
    int boards;
};

// Two-unit conveyor slots. Logs enter from the west, stop at the saw,
// then the output belt takes bundles around the machine to the east.
class Sawmill {
    static constexpr int logs = 8, yield = 3;
    static constexpr PointXZ intake{1, 1}, saw{9, 1}, exit{17, 7};
    engine::World world_;
    engine::SquareGrid grid_{{{0, 0}, {18, 8}}, 1, {{{10, 0}, {14, 6}}}};
    std::array<Entity, logs> arrivals_{};
    int admitted_ = 0, shipped_ = 0, delivered_ = 0, blocked_ = 0;

public:
    void step() {
        // Advance the front of the belt first, even when a stage change moved its ECS row.
        for (int i = shipped_; i < admitted_; ++i) {
            const Entity e = arrivals_[i];
            auto& p        = *world_.get<PointXZ>(e);
            if (const auto* bundle = world_.get<Bundle>(e)) {
                p = grid_.slide(p, p.z < exit.z ? PointXZ{0, 2} : PointXZ{2, 0});
                if (p == exit) {
                    if (i != shipped_ || !grid_.erase(p))
                        throw std::logic_error("shipment out of order");
                    delivered_ += bundle->boards;
                    ++shipped_;
                    world_.destroy(e);
                }
            } else if (auto* job = world_.get<Cutting>(e)) {
                if (--job->remaining == 0) {
                    world_.remove<Cutting>(e);
                    world_.set(e, Bundle{yield});
                }
            } else {
                const auto next = grid_.slide(p, {2, 0});
                if (next == p) ++blocked_;
                p = next;
                if (p == saw) {
                    world_.remove<Log>(e);
                    world_.set(e, Cutting{3});
                }
            }
        }
        if (admitted_ < logs && grid_.insert(intake))
            arrivals_[admitted_++] = world_.create(intake, Log{});
        if (world_.size() != std::size_t(admitted_ - shipped_) || delivered_ != shipped_ * yield)
            throw std::logic_error("lost material");
    }

    void print(unsigned tick) {
        std::array<std::string, 4> rows{"....>>>>.", "....^##..", "....^##..", ">>>>+##.."};
        auto draw = [&](auto stage, char symbol) {
            world_.each<const PointXZ, decltype(stage)>([&](Entity, const PointXZ& p, const auto&) {
                rows.at(3 - p.z / 2).at(p.x / 2) = symbol;
            });
        };
        draw(Log{}, 'L');
        draw(Cutting{}, 'S');
        draw(Bundle{}, 'B');
        if (tick > 1) std::cout << "\033[8A";
        std::cout << "SAWMILL  /  tick " << tick << "  /  boards " << delivered_ << "\n\n";
        for (const auto& row : rows)
            std::cout << "  " << row << '\n';
        std::cout << "\nL log   S sawing   B bundle\n" << std::flush;
    }

    bool complete() const { return shipped_ == logs && !world_.size(); }
    int delivered() const { return delivered_; }
    int blocked() const { return blocked_; }
};
}  // namespace

int main(int argc, char** argv) {
    bool paced = argc == 2 && std::string_view(argv[1]) == "--paced";
    if (argc != 1 && !paced) {
        std::cerr << "Usage: sawmill [--paced]\n";
        return 2;
    }
    Sawmill mill;
    TickPacer<8> pacer;
    unsigned tick = 0;
    while (!mill.complete() && tick < 100) {
        ++tick;
        if (paced) pacer.wait(tick);
        mill.step();
        if (paced) mill.print(tick);
    }
    std::cout << "ticks=" << tick << " boards=" << mill.delivered()
              << " blocked_moves=" << mill.blocked() << '\n';
    return mill.complete() && mill.blocked() > 0 ? 0 : 1;
}
