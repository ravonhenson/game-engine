#pragma once
#include <optional>

#include "engine/udp.h"
#include "siege/protocol.h"

namespace experiment {
struct ConnectionOptions {
    // An explicit server enables clock sampling, even on loopback.
    std::optional<engine::udp::IPv4> server;
    std::uint16_t port = 4040;
    unsigned delay = 0, jitter = 0;
    unsigned lead    = 2;
    bool check_clock = false;
};

// The network thread calls these hooks only for the watched endpoint.
class ClientView {
public:
    explicit ClientView(siege::PlayerId id) : player(id) {}
    virtual ~ClientView() = default;
    const siege::PlayerId player;
    virtual void begin(siege::wire::Time session, siege::PublishedSnapshot spawn)        = 0;
    virtual siege::Movement command(siege::wire::Tick tick, siege::Movement recorded)    = 0;
    virtual void verified(siege::PublishedSnapshot snapshot, siege::wire::Time received) = 0;
    virtual bool cancelled() const                                                       = 0;
};

// One endpoint. No replay, other players' commands or full-session receipt matrix.
int run_player(const ConnectionOptions& options, unsigned players, unsigned ticks,
               ClientView& view);
}  // namespace experiment
