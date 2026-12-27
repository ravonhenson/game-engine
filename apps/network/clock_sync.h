#pragma once

#include <limits>
#include <optional>

#include "siege/protocol.h"

namespace experiment {
// Translate the first server cutoff into a local deadline. With equal clock
// rates and nonnegative transit times, each direction gives one bound.
struct StartWindow {
    using Time = siege::wire::Time;
    Time earliest, latest;
    Time width() const { return latest - earliest; }
    Time midpoint() const { return earliest + width() / 2; }
    Time uncertainty() const { return (width() + 1) / 2 + 1; }  // Microsecond rounding.
};

inline std::optional<StartWindow> start_window(const siege::wire::ClockReply& reply,
                                               siege::wire::Time received) {
    const auto [epoch, id, sent] = reply.probe;
    if (received < sent || reply.server_receive > reply.server_send || reply.server_send > epoch ||
        epoch - reply.server_receive > 1'000'000 ||
        received > std::numeric_limits<StartWindow::Time>::max() - 1'000'000)
        return {};
    StartWindow sample{sent + (epoch - reply.server_receive),
                       received + (epoch - reply.server_send)};
    if (sample.earliest > sample.latest) return {};
    return sample;
}

// Project a post-match probe back to the same server epoch. The difference
// between this window and the startup window bounds the change in clock offset.
inline std::optional<StartWindow> closing_window(const siege::wire::ClockReply& reply,
                                                 siege::wire::Time received) {
    const auto [epoch, id, sent] = reply.probe;
    if (received < sent || reply.server_receive < epoch ||
        reply.server_send < reply.server_receive || reply.server_receive - epoch > sent ||
        reply.server_send - epoch > received)
        return {};
    StartWindow sample{sent - (reply.server_receive - epoch),
                       received - (reply.server_send - epoch)};
    if (sample.earliest > sample.latest) return {};
    return sample;
}
}  // namespace experiment
