#include <iostream>

#include "client.h"
#include "common.h"

namespace {
using namespace experiment;
using namespace siege;
ClientOptions parse(int argc, char** argv) {
    ClientOptions opt;
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 == argc) throw std::invalid_argument("missing argument value");
        const std::string_view key = argv[i], value = argv[i + 1];
        if (key == "--replay")
            opt.replay = value;
        else if (key == "--player")
            opt.player = number(value, 1, max_players);
        else if (key == "--count")
            opt.count = number(value, 1, max_players);
        else if (key == "--server")
            opt.server = lab_address(value);
        else if (key == "--check-clock")
            opt.check_clock = number(value, 0, 1);
        else if (key == "--port")
            opt.port = number(value, 1, 65535);
        else if (key == "--lead-ticks")
            opt.lead = number(value, 1, input_window - 1);
        else if (key == "--delay-us")
            opt.delay = number(value, 0, 30'000);
        else if (key == "--jitter-us")
            opt.jitter = number(value, 0, 30'000);
        else if (key == "--trace")
            opt.trace = value;
        else if (key == "--batch-trace")
            opt.batch_trace = value;
        else
            throw std::invalid_argument("invalid client option " + std::string(key));
    }
    if (opt.replay.empty() || opt.replay == opt.trace)
        throw std::invalid_argument("expected --replay FILE and optional distinct --trace FILE");
    if (opt.check_clock && !opt.server)
        throw std::invalid_argument("--check-clock 1 requires an explicit --server");
    if (!opt.batch_trace.empty() && (opt.batch_trace == opt.trace || opt.batch_trace == opt.replay))
        throw std::invalid_argument("expected a distinct --batch-trace FILE");
    if (opt.delay + opt.jitter > 30'000)
        throw std::invalid_argument("combined downstream delay exceeds the 30 ms test window");
    return opt;
}

}  // namespace

int main(int argc, char** argv) try {
    return experiment::run_clients(parse(argc, argv));
} catch (const std::exception& e) {
    std::cerr << "siege_client: " << e.what() << '\n';
    return 1;
}
