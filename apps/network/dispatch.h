#pragma once
#include <sstream>

#include "common.h"

namespace experiment {
// Opt-in, same-host diagnostics. Each complete row covers one second of
// scheduled ticks. Neither the protocol nor the scored trace schema changes.
struct Dispatch {
    Time session{};
    Tick last{};
    unsigned players{};
    Time p50{}, p99{};
    unsigned late{};
    std::uint64_t bytes{};
    Time elapsed{};

    static constexpr unsigned window = siege::tick_rate;
    static constexpr auto header =
        "session,last_tick,players,p50_us,p99_us,late_ticks,payload_bytes,elapsed_us\n";

    void write(std::ostream& out) const {
        out << session << ',' << last << ',' << players << ',' << p50 << ',' << p99 << ',' << late
            << ',' << bytes << ',' << elapsed << std::endl;
    }

    static std::optional<Dispatch> parse(std::string row) {
        std::replace(row.begin(), row.end(), ',', ' ');
        std::istringstream in(row);
        Dispatch d;
        if (!(in >> d.session >> d.last >> d.players >> d.p50 >> d.p99 >> d.late >> d.bytes >>
              d.elapsed) ||
            !d.elapsed || !d.last || d.last % window || d.late > window || d.p50 > d.p99)
            return {};
        return d;
    }
};
}  // namespace experiment
