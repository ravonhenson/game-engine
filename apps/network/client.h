#pragma once
#include <string>

#include "player.h"

namespace experiment {
struct ClientOptions : ConnectionOptions {
    siege::PlayerId player = 0;  // First player in this worker, or zero for all.
    unsigned count         = 0;  // A lone --player retains its single-player meaning.
    bool bots              = false;
    std::string replay, trace, batch_trace;
};

// The benchmark drives recorded inputs and can verify overrides for a local view.
int run_clients(const ClientOptions& options, ClientView* view = nullptr);
}  // namespace experiment
