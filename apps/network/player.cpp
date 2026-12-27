#include "player.h"

#include <iostream>

#include "session.h"

namespace experiment {
namespace {
using namespace siege;

class PlayerDriver final : public SessionDriver {
public:
    PlayerDriver(ClientView& view, PublishedSnapshot spawn)
        : view_(view), spawn_(std::move(spawn)) {}
    void begin(Time, Time local_start) override { view_.begin(local_start, std::move(spawn_)); }
    bool cancelled() const override { return view_.cancelled(); }
    std::span<const Movement> commands(Tick tick) override {
        command_ = view_.command(tick, {view_.player});
        return {&command_, 1};
    }
    void verified(std::size_t, PublishedSnapshot state, std::uint64_t, Time received) override {
        view_.verified(std::move(state), received);
    }

private:
    ClientView& view_;
    PublishedSnapshot spawn_;
    Movement command_{};
};
}  // namespace

int run_player(const ConnectionOptions& opt, unsigned players, unsigned ticks, ClientView& view) {
    // Only tick zero is known locally. Later authoritative positions come from UDP.
    PlayerDriver driver(view, std::make_shared<const Snapshot>(spawn_state(players)));
    const auto result = run_session(opt, players, ticks, view.player, 1, driver);
    if (!result) return 0;
    std::cout << "player id=" << view.player << " session=" << result->session
              << " verified=" << result->verified << " checksum=" << result->final_checksum << '\n';
    return result->complete(1, ticks) && (!opt.check_clock || result->closing) ? 0 : 1;
}
}  // namespace experiment
