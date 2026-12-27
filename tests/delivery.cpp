#include "delivery.h"

#include <iostream>

#include "clock_sync.h"

#define CHECK(...)                                                  \
    do {                                                            \
        if (!(__VA_ARGS__)) {                                       \
            std::cerr << "Delivery failed at " << __LINE__ << '\n'; \
            return 1;                                               \
        }                                                           \
    } while (false)

int main() {
    using namespace experiment;
    // Translate across unrelated monotonic origins in both directions. Each
    // exchange spends 10 us on the server and 30 us total in transit.
    constexpr Time far = 12'000'000'000;
    for (auto host : {Time(10'000), far}) {
        const Time local = host == far ? 10'000 : far;
        auto sample = start_window({{host + 1000, 1, local}, host + 10, host + 20}, local + 40);
        CHECK(sample && sample->earliest == local + 990 && sample->latest == local + 1020);
        CHECK(sample->midpoint() == local + 1005 && sample->uncertainty() == 16);
        // A second exchange ten seconds later sees a +40 us change in offset.
        auto end = closing_window(
            {{host + 1000, 1, local + 10'000'040}, host + 10'000'010, host + 10'000'020},
            local + 10'000'080);
        CHECK(end && end->midpoint() == sample->midpoint() + 40 && end->uncertainty() == 16);
    }
    CHECK(!start_window({{1000, 1, 500}, 800, 901}, 600));
    CHECK(!start_window({{1000, 1, 500}, 999, 1001}, 600));
    CHECK(!start_window({{1000, 1, 500}, 800, 810}, 499));
    CHECK(!start_window({{1000, 1, 500}, 800, 810}, missing));
    CHECK(!closing_window({{1000, 1, 500}, 900, 910}, 600));
    CHECK(!closing_window({{1000, 1, 500}, 1510, 1520}, 600));
    CHECK(!closing_window({{1000, 1, 500}, 1100, 1210}, 600));
    CHECK(private_address(lab_address("10.0.0.1")) && private_address(lab_address("172.31.255.1")));
    CHECK(private_address(lab_address("192.168.0.1")));
    CHECK(!private_address(engine::udp::parse_ipv4("172.32.0.1")));
    CHECK(!private_address(0));
    CHECK((Endpoint{0x0a000001, 2345} != Endpoint{0x0a000002, 2345}));
    // A repair arrives at 38 ms. The next full snapshot was usable at 21 ms.
    DeliveryReport r(100'000, {{105'000, 138'000}, {122'000, 121'000}, {158'333, 0}});
    CHECK(r.exact.whole == std::vector<Time>{missing, 5334, 38'000});
    CHECK(r.convergence.whole == std::vector<Time>{missing, 5334, 21'000});
    CHECK(r.exact.absent == 1 && r.exact.late == 2);
    CHECK(r.convergence.absent == 1 && r.convergence.late == 1);
    CHECK(p99(r.exact.whole) == "missing");
    DeliveryReport gap(100'000, {{0}, {0}, {135'000}});
    CHECK(gap.exact.absent == 2 && !gap.convergence.absent);
    CHECK(gap.convergence.whole.back() == 35'000);
    std::vector<Time> delays(100, 5000);
    delays[0] = missing;
    CHECK(p99(delays) == "5000");
    delays.back() = delays.front() = missing;
    CHECK(p99(delays) == "missing");
}
