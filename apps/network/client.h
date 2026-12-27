#pragma once
#include <optional>
#include <string>

#include "engine/udp.h"
#include "siege/protocol.h"

namespace experiment {
struct ClientOptions {
    // An explicit server enables clock sampling, even on loopback.
    std::optional<engine::udp::IPv4> server;
    std::uint16_t port     = 4040;
    siege::PlayerId player = 0;  // First player in this worker, or zero for all.
    unsigned count         = 0;  // A lone --player retains its single-player meaning.
    unsigned delay = 0, jitter = 0;
    unsigned lead    = 2;
    bool check_clock = false;
    std::string replay, trace, batch_trace;
};

// The network thread calls these hooks only for the watched endpoint.
// A live session drives the full roster so it can verify replacement inputs.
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

int run_clients(const ClientOptions& options, ClientView* view = nullptr);
}  // namespace experiment
