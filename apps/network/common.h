#pragma once
#include <algorithm>
#include <charconv>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

#include "engine/udp.h"
#include "siege/protocol.h"

namespace experiment {
using namespace siege::wire;
using engine::udp::Endpoint;
using engine::udp::IPv4;
using engine::udp::now;
using engine::udp::SocketSet;
inline constexpr Time timeout = 30'000'000;
inline constexpr Time budget  = 25'000;
inline constexpr Time missing = std::numeric_limits<Time>::max();

// The experiment is for a trusted lab. Keep explicit addresses and peers on
// loopback or a private IPv4 network. Never bind the server to every interface.
inline bool private_address(IPv4 ip) {
    return ip == engine::udp::loopback || (ip >> 24) == 10 || (ip >> 20) == 0xac1 ||
           (ip >> 16) == 0xc0a8;
}
inline IPv4 lab_address(std::string_view value) {
    const auto ip = engine::udp::parse_ipv4(value);
    if (!private_address(ip)) throw std::invalid_argument("expected 127.0.0.1 or private IPv4");
    return ip;
}

inline unsigned number(std::string_view arg, unsigned min = 1,
                       unsigned max = std::numeric_limits<unsigned>::max()) {
    unsigned value;
    const auto end    = arg.data() + arg.size();
    const auto parsed = std::from_chars(arg.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end || value < min || value > max)
        throw std::invalid_argument("invalid number " + std::string(arg));
    return value;
}

inline std::ofstream output(const std::string& path) {
    std::ofstream file;
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file.open(path);
    return file;
}

// Nearest rank. Missing observations stay in the denominator and sort last.
inline std::string p99(std::vector<Time>& samples) {
    auto it = samples.begin() + (samples.size() - 1 - samples.size() / 100);
    std::nth_element(samples.begin(), it, samples.end());
    return *it == missing ? "missing" : std::to_string(*it);
}
inline const char* name(Policy policy) {
    return policy == Policy::strict ? "strict" : "eventual";
}
}  // namespace experiment
