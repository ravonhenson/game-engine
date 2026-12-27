#pragma once
#include "clock_sync.h"
#include "player.h"
#include "usage.h"

namespace experiment {
struct Backlog {
    std::size_t queued{};
    Time overdue{};
};

// The UDP session owns pacing, replicas, clock translation and ACKs.
// A driver supplies just its assigned players' commands in ascending ID order.
class SessionDriver {
public:
    virtual ~SessionDriver()                                     = default;
    virtual void begin(Time session, Time local_start)           = 0;
    virtual std::span<const siege::Movement> commands(Tick tick) = 0;
    virtual void verified(std::size_t local, siege::PublishedSnapshot state, std::uint64_t checksum,
                          Time received)                         = 0;
    virtual bool cancelled() const { return false; }
    virtual bool measure_backlog() const { return false; }
    virtual void sent(Tick, Time, Backlog) {}
};

struct SessionStats {
    Time session{}, local_start{}, uncertainty{};
    Policy policy{};
    std::optional<SnapshotFormat> format;
    std::uint64_t verified{}, duplicates{}, final_checksum{};
    unsigned final_receipts{};
    int receive_bytes{};
    std::optional<StartWindow> closing;
    Usage usage;

    bool complete(unsigned count, unsigned ticks) const {
        return policy == Policy::strict ? verified == Tick(count) * ticks : final_receipts == count;
    }
};

// Cancellation returns no result. Socket and protocol errors propagate to the application.
[[nodiscard]] std::optional<SessionStats> run_session(const ConnectionOptions& options,
                                                      unsigned roster, unsigned ticks,
                                                      siege::PlayerId first, unsigned count,
                                                      SessionDriver& driver);
}  // namespace experiment
