#include "siege/replication.h"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace siege::wire {
DeliveryWindow::DeliveryWindow(Time session, unsigned players, unsigned ticks, Policy policy,
                               SnapshotFormat format)
    : session_(session), players_(players), ticks_(ticks), policy_(policy), format_(format) {
    if (!session || !players || players > max_players || !ticks ||
        session > std::numeric_limits<Time>::max() - cutoff(0, Tick(ticks) + retries + 1))
        throw std::invalid_argument("invalid delivery window");
}

const Delivery& DeliveryWindow::publish(const Snapshot& snapshot) {
    if (snapshot.tick != published_ + 1 || snapshot.tick > ticks_ ||
        snapshot.players.size() != players_)
        throw std::invalid_argument("snapshot outside delivery sequence");
    auto& frame   = frames_[snapshot.tick % frames_.size()];
    frame.packets = encode(session_, snapshot, format_);
    frame.acknowledged.assign(players_, false);
    frame.tick = published_ = snapshot.tick;
    return frame;
}

bool DeliveryWindow::acknowledge(Ack ack, Time received) {
    if (ack.session != session_ || !ack.id || ack.id > players_ || !ack.tick ||
        ack.tick > published_)
        return false;
    auto& frame = frames_[ack.tick % frames_.size()];
    // Ring reuse alone does not expire the last frames. The end is exclusive
    // even when the socket wait wakes up after the requested cutoff.
    if (frame.tick != ack.tick || received < cutoff(session_, ack.tick) ||
        received >= cutoff(session_, ack.tick + retries + 1))
        return false;
    if (!frame.acknowledged[ack.id - 1]) {
        frame.acknowledged[ack.id - 1] = true;
        ++acknowledged_;
    }
    return true;
}

const Delivery* DeliveryWindow::repair(Tick dispatch_tick, unsigned age) const {
    if (!age || age > retries || age >= dispatch_tick) return nullptr;
    const auto target = dispatch_tick - age;
    if (policy_ == Policy::eventual && target != ticks_) return nullptr;
    const auto& frame = frames_[target % frames_.size()];
    return frame.tick == target ? &frame : nullptr;
}

std::vector<RepairPass> DeliveryWindow::repairs(Tick dispatch_tick, unsigned first) const {
    static_assert(retries == 2);
    const auto* last  = repair(dispatch_tick, 2);
    const auto* fresh = repair(dispatch_tick, 1);
    // A player that acknowledged the other frame lost a packet. A player missing
    // both has stalled, so more traffic is less likely to help. Within each
    // group the older frame goes first because this is its final attempt.
    std::vector<RepairPass> passes;
    for (bool stalled : {false, true})
        for (const auto* frame : {last, fresh}) {
            if (!frame) continue;
            const auto* other = frame == last ? fresh : last;
            RepairPass pass{frame, {}};
            for (unsigned n = 0; n < players_; ++n) {
                const auto i = (first + n) % players_;
                if (!frame->acknowledged[i] && (other && !other->acknowledged[i]) == stalled)
                    pass.players.push_back(i);
            }
            if (!pass.players.empty()) passes.push_back(std::move(pass));
        }
    return passes;
}

bool DeliveryWindow::complete() const {
    if (published_ != ticks_) return false;
    if (policy_ == Policy::strict) return acknowledged_ == Tick(players_) * ticks_;
    const auto& last = frames_[ticks_ % frames_.size()];
    return std::ranges::all_of(last.acknowledged, [](bool bit) { return bit; });
}

Replica::Replica(Time session, PlayerId id, unsigned players, unsigned ticks)
    : session_(session), id_(id), ticks_(ticks), assembler_(session, players) {
    if (!session || !id || id > players || players > max_players || !ticks)
        throw std::invalid_argument("invalid player replica");
}

Input Replica::input(Tick tick, Movement command) const {
    if (command.id != id_ || !tick || tick > ticks_)
        throw std::invalid_argument("input outside player session");
    return {session_, tick, command};
}

Replica::Receipt Replica::receive(const Fragment& part) {
    if (part.tick > ticks_) return {};
    Receipt result;
    result.duplicate = assembler_.verified(part);
    if (!result.duplicate) result.state = assembler_.receive(part);
    // Repairs repeat every fragment. Repeat an ACK only on fragment zero so
    // one lost ACK cannot multiply into an ACK per fragment.
    if (result.state || (result.duplicate && !part.index))
        result.ack = Ack{session_, part.tick, id_};
    return result;
}
}  // namespace siege::wire
