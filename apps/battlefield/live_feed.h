#pragma once
#include <atomic>
#include <mutex>

#include "client.h"
#include "playback.h"
#include "siege/prediction.h"

namespace battlefield {
struct LiveFrame {
    siege::wire::Time session{}, received{}, corrected{};
    siege::PublishedSnapshot previous, lower, upper, latest;
    siege::Prediction local;
    float correction_mm{};
    double alpha{};
    bool holding{};

    void sample(std::span<engine::Instance> units, bool predicted) const;
};

// Only this bridge sees both threads. The network thread predicts and publishes.
// The renderer copies a few immutable handles under the lock, then samples outside it.
class LiveFeed final : public experiment::ClientView {
public:
    LiveFeed(siege::PlayerId id, siege::wire::Tick last_tick)
        : ClientView(id), last_tick_(last_tick) {}
    void begin(siege::wire::Time session, siege::PublishedSnapshot spawn) override;
    siege::Movement command(siege::wire::Tick tick, siege::Movement recorded) override;
    void verified(siege::PublishedSnapshot snapshot, siege::wire::Time received) override;
    bool cancelled() const override { return stop.load(); }

    void steer(int dx, int dz);
    void automatic() { control_ = -1; }
    bool manual() const { return control_ >= 0; }
    LiveFrame frame(siege::wire::Time now, unsigned buffer, bool interpolate) const;
    std::atomic<bool> stop{};

private:
    const siege::wire::Tick last_tick_;
    std::atomic<int> control_{-1};
    std::optional<siege::Predictor> predictor_;
    mutable std::mutex mutex_;
    LiveFrame published_;
    // Receiving allows gaps and late repairs, unlike the consecutive server history.
    std::array<siege::PublishedSnapshot, siege::Predictor::capacity> slots_;
};
}  // namespace battlefield
