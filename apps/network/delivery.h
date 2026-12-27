#pragma once
#include "common.h"

namespace experiment {
// One row per scheduled tick, one column per receiver. Zero means unseen.
// Calculate both contracts from the same observations, including late repairs.
struct Score {
    std::vector<Time> recipients;
    std::vector<Time> whole;
    std::uint64_t absent{}, late{};

    void record(Time delay, Time& slowest) {
        if (delay == missing)
            ++absent;
        else if (delay >= budget)
            ++late;
        recipients.push_back(delay);
        slowest = std::max(slowest, delay);
    }
};

struct DeliveryReport {
    Score exact, convergence;
    explicit DeliveryReport(Time session, const std::vector<std::vector<Time>>& received) {
        std::vector<Time> earliest(received.front().size(), missing);
        for (auto tick = received.size(); tick; --tick) {
            const auto due = cutoff(session, tick);
            Time last = 0, fresh = 0;
            for (unsigned i = 0; i < earliest.size(); ++i) {
                auto at = received[tick - 1][i];
                if (at) earliest[i] = std::min(earliest[i], at);
                exact.record(at ? at - due : missing, last);
                convergence.record(earliest[i] == missing ? missing : earliest[i] - due, fresh);
            }
            exact.whole.push_back(last);
            convergence.whole.push_back(fresh);
        }
    }
};
}  // namespace experiment
