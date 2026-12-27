#pragma once
#include "siege/protocol.h"

namespace siege::wire {
// Each snapshot is encoded once. The send loop borrows these bytes until slot reuse.
struct Delivery {
    Tick tick{};
    std::vector<Bytes> packets;
    std::vector<bool> acknowledged;
};

// One authoritative match. The caller checks the sending endpoint and
// supplies the server's monotonic receipt time, including during the final drain.
// One resend pass over a single frame, with zero-based recipients in send order.
struct RepairPass {
    const Delivery* frame;
    std::vector<unsigned> players;
};

class DeliveryWindow {
public:
    DeliveryWindow(Time session, unsigned players, unsigned ticks, Policy policy,
                   SnapshotFormat format = SnapshotFormat::full32);
    [[nodiscard]] const Delivery& publish(const Snapshot& snapshot);
    [[nodiscard]] bool acknowledge(Ack ack, Time received);
    [[nodiscard]] const Delivery* repair(Tick dispatch_tick, unsigned age) const;
    // Every unacknowledged recipient due at this cutoff, most recoverable first.
    // Players start from the given index and wrap around within each pass.
    [[nodiscard]] std::vector<RepairPass> repairs(Tick dispatch_tick, unsigned first) const;
    [[nodiscard]] std::uint64_t acknowledged() const { return acknowledged_; }
    [[nodiscard]] bool complete() const;

private:
    Time session_;
    unsigned players_, ticks_;
    Policy policy_;
    SnapshotFormat format_;
    Tick published_{};
    std::uint64_t acknowledged_{};
    std::array<Delivery, retries + 1> frames_;
};

// One player's bounded protocol state, independent of any recording or socket.
class Replica {
public:
    struct Receipt {
        PublishedSnapshot state;
        std::optional<Ack> ack;
        bool duplicate{};
    };

    Replica(Time session, PlayerId id, unsigned players, unsigned ticks);
    [[nodiscard]] Input input(Tick tick, Movement command) const;
    [[nodiscard]] Receipt receive(const Fragment& part);

private:
    Time session_;
    PlayerId id_;
    unsigned ticks_;
    Assembler assembler_;
};
}  // namespace siege::wire
