#pragma once
#include <sys/resource.h>

#include <cerrno>
#include <ostream>
#include <system_error>

#include "common.h"

namespace experiment {
// Measure process CPU between two samples. The RSS high-water mark also
// includes setup, in particular any precomputed recording held by the process.
struct Usage {
    Time wall = now(), user, system, peak_kib;

    Usage() {
        rusage stats{};
        if (getrusage(RUSAGE_SELF, &stats))
            throw std::system_error(errno, std::generic_category(), "getrusage");
        auto us  = [](timeval t) { return Time(t.tv_sec) * 1'000'000 + t.tv_usec; };
        user     = us(stats.ru_utime);
        system   = us(stats.ru_stime);
        peak_kib = stats.ru_maxrss;
#ifdef __APPLE__
        peak_kib /= 1024;  // Darwin reports bytes, Linux reports KiB.
#endif
    }

    Usage since(const Usage& start) const {
        auto result = *this;
        result.wall -= start.wall;
        result.user -= start.user;
        result.system -= start.system;
        return result;
    }

    friend std::ostream& operator<<(std::ostream& out, const Usage& u) {
        return out << " wall_us=" << u.wall << " user_us=" << u.user << " system_us=" << u.system
                   << " peak_rss_kib=" << u.peak_kib;
    }
};
}  // namespace experiment
