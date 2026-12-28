// The snapshot test runs the server and both replay workers on real UDP sockets.
// Only their clocks and blocking waits are replaced. A descheduled process holds
// the entire test at the same instant, including while the fanout lanes run.
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

#include "engine/udp.h"

namespace engine::udp {
namespace {
Time current = 1'000'000;

struct Clock {
    int fd;

    Clock() {
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        const auto* path   = std::getenv("SNAPSHOT_TEST_CLOCK");
        if (!path || std::strlen(path) >= sizeof(address.sun_path))
            throw std::runtime_error("expected a snapshot test clock socket");
        std::strcpy(address.sun_path, path);
        fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) throw std::runtime_error("cannot open snapshot test clock");
        if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address))) {
            close(fd);
            throw std::runtime_error("cannot connect to snapshot test clock");
        }
    }
    ~Clock() { close(fd); }

    void advance(Time remaining) const {
        // One byte in each direction, in microseconds. Recheck the socket at
        // least every 250 us in case a peer sent after our nonblocking poll.
        const auto request = std::uint8_t(std::min<Time>(remaining, 250));
        std::uint8_t step{};
        if (write(fd, &request, 1) != 1 || read(fd, &step, 1) != 1 || !step || step > request)
            throw std::runtime_error("invalid snapshot test clock step");
        current += step;
    }
};
}  // namespace

Time now() {
    return current;
}

int SocketSet::wait_for_data(Time remaining) {
    const int ready = poll(sockets_.data(), sockets_.size(), 0);
    if (ready) return ready;
    static const Clock clock;
    clock.advance(remaining);
    return 0;  // Recheck the deadline before accepting any more datagrams.
}
}  // namespace engine::udp
