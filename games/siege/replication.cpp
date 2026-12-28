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
    late_.resize(players);
    early_.resize(players);
    if (format == SnapshotFormat::delta8 && policy != Policy::strict)
        throw std::invalid_argument("delta8 requires strict delivery");
}

const Delivery& DeliveryWindow::publish(const Snapshot& snapshot) {
    if (snapshot.tick != published_ + 1 || snapshot.tick > ticks_ ||
        snapshot.players.size() != players_)
        throw std::invalid_argument("snapshot outside delivery sequence");
    auto& frame     = frames_[snapshot.tick % frames_.size()];
    const auto base = format_ == SnapshotFormat::delta8 ? baseline_tick(snapshot.tick) : 0;
    frame.packets =
        encode(session_, snapshot, format_, base ? &anchors_[anchor_slot(base)] : nullptr);
    if (format_ == SnapshotFormat::delta8 && is_anchor(snapshot.tick))
        anchors_[anchor_slot(snapshot.tick)] = snapshot;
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

RepairPass DeliveryWindow::early_repairs(Tick dispatch_tick, unsigned first, unsigned limit) {
    RepairPass pass{repair(dispatch_tick, 1), {}};
    if (!pass.frame || !limit) return pass;
    const auto& ack = pass.frame->acknowledged;
    // A late tail can look like scattered holes as ACKs arrive. Require
    // an isolated gap, and remember clients routinely still in flight at
    // this point even when their ACK beats the later repair pass.
    constexpr unsigned radius = 16;
    for (unsigned n = 0; n < players_; ++n) {
        const auto i = (first + n) % players_;
        if (ack[i]) continue;
        auto& history       = early_[i];
        const auto previous = history.missing;
        history.missing     = dispatch_tick;
        if (pass.players.size() == limit || late_[i] || (previous && dispatch_tick <= previous + 4))
            continue;
        const auto begin = i > radius ? i - radius : 0;
        const auto end   = std::min(i + radius + 1, players_);
        if (end - begin < 5 || std::count(ack.begin() + begin, ack.begin() + end, false) != 1)
            continue;
        history.sent = dispatch_tick;
        pass.players.push_back(i);
    }
    return pass;
}

std::vector<RepairPass> DeliveryWindow::repairs(Tick dispatch_tick, unsigned first) {
    static_assert(retries == 2);
    // One late ACK takes four on-time ones to forget, so a client that is late only
    // some of the time still counts as slow. The cap forgives it within about a second.
    constexpr unsigned late_step = 4;
    const auto* fresh            = repair(dispatch_tick, 1);
    const auto* last             = repair(dispatch_tick, 2);
    if (fresh)
        for (unsigned i = 0; i < players_; ++i)
            late_[i] = fresh->acknowledged[i] ? late_[i] - (late_[i] > 0)
                                              : std::min(late_[i] + late_step, 64u);
    // An ACK missing from a player who is usually on time suggests a lost packet.
    // A slow client's ACKs are late every tick and usually need no resend. The first
    // attempt goes before the second, which often lands too close to the ACK deadline.
    std::vector<RepairPass> passes;
    for (bool slow : {false, true})
        for (const auto* frame : {fresh, last}) {
            if (!frame) continue;
            RepairPass pass{frame, {}};
            for (unsigned n = 0; n < players_; ++n) {
                const auto i = (first + n) % players_;
                if (frame == fresh && early_[i].sent == dispatch_tick) continue;
                if (!frame->acknowledged[i] && (late_[i] > late_step) == slow)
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
