#include <time.h>

#include <algorithm>
#include <cerrno>

#include "engine/udp.h"

namespace engine::udp {
Time now() {
    timespec value{};
    if (clock_gettime(CLOCK_MONOTONIC, &value))
        throw std::system_error(errno, std::generic_category(), "clock_gettime");
    return Time(value.tv_sec) * 1'000'000 + value.tv_nsec / 1000;
}

int SocketSet::wait_for_data(Time remaining) {
    const int timeout = int(std::min<Time>(60'000, (remaining + 999) / 1000));
    return poll(sockets_.data(), sockets_.size(), timeout);
}
}  // namespace engine::udp
