#include "live_feed.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace battlefield {
using namespace siege;

void LiveFeed::begin(wire::Time session, PublishedSnapshot spawn) {
    predictor_.emplace(player, *spawn);
    std::lock_guard lock(mutex_);
    published_.session = session;
    published_.local   = predictor_->status();
    published_.latest = slots_[0] = std::move(spawn);
}

void LiveFeed::steer(int dx, int dz) {
    if (dx < -1 || dx > 1 || dz < -1 || dz > 1) throw std::invalid_argument("invalid steering");
    control_ = (dx + 1) + 3 * (dz + 1);
}

Movement LiveFeed::command(wire::Tick tick, Movement recorded) {
    const int code      = control_.load();
    const auto movement = code < 0 ? recorded : Movement{player, code % 3 - 1, code / 3 - 1};
    predictor_->submit(tick, movement);
    std::lock_guard lock(mutex_);
    published_.local = predictor_->status();
    return movement;
}

void LiveFeed::verified(PublishedSnapshot snapshot, wire::Time received) {
    const bool advanced = predictor_->reconcile(*snapshot);
    std::lock_guard lock(mutex_);
    auto& slot = slots_[snapshot->tick % slots_.size()];
    if (!slot || snapshot->tick > slot->tick) slot = snapshot;
    if (!advanced) return;
    published_.latest   = std::move(snapshot);
    published_.local    = predictor_->status();
    published_.received = received;
    if (published_.local.error_mm > 0) {
        published_.corrected     = received;
        published_.correction_mm = published_.local.error_mm;
    }
}

LiveFrame LiveFeed::frame(wire::Time now, unsigned buffer, bool smooth) const {
    std::lock_guard lock(mutex_);
    auto f = published_;
    if (!f.latest) return f;
    auto at = [&](wire::Tick t) -> PublishedSnapshot {
        const auto& s = slots_[t % slots_.size()];
        return s && s->tick == t ? s : nullptr;
    };
    // Keep the pose and heading at a held tick when its predecessor is known.
    auto endpoint = [&] {
        if (f.lower && f.lower->tick) f.previous = at(f.lower->tick - 1);
        return f;
    };
    f.lower = f.latest;
    if (!smooth) return endpoint();
    const double target =
        now < f.session
            ? 0.
            : std::max(0., 1. + double(now - f.session) * tick_rate / 1'000'000. - buffer);
    const auto low = wire::Tick(target);
    if (low >= f.latest->tick) {
        // The ACK drain after the last tick is intentional. It has no successor.
        f.holding = f.latest->tick < last_tick_ && target > f.latest->tick;
        return endpoint();
    }
    f.lower = at(low);
    f.upper = at(low + 1);
    if (f.lower && f.upper) {
        f.alpha = target - low;
        return f;
    }
    // Hold the last state at or before the playhead. Never bridge an unseen tick.
    f.holding = true;
    f.upper.reset();
    for (unsigned back = 1; !f.lower && back <= low && back < slots_.size(); ++back)
        f.lower = at(low - back);
    return endpoint();
}

void LiveFrame::sample(std::span<engine::Instance> units, bool predicted) const {
    if (!lower) throw std::logic_error("missing presentation state");
    if (upper || previous) {
        const auto& a = upper ? lower : previous;
        const auto& b = upper ? upper : lower;
        if (!interpolate(*a, *b, upper ? alpha : 1., units))
            throw std::logic_error("invalid presentation pair");
    } else {
        still(*lower, units);
    }
    const auto id    = local.position.id;
    auto& soldier    = units[id - 1];
    predicted        = predicted && !local.suspended;
    const auto& pos  = predicted ? local.position : latest->players[id - 1];
    soldier.position = {pos.x * .001f, 0, pos.z * .001f};
    if (predicted) {
        const bool moving = local.input.dx || local.input.dz;
        if (moving) soldier.yaw = std::atan2(float(local.input.dx), float(local.input.dz));
        soldier.pose = std::uint32_t(local.sent % frames) + (moving ? 0 : frames);
    }
}
}  // namespace battlefield
