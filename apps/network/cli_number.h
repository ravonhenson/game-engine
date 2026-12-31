#pragma once
#include <charconv>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace experiment {
inline unsigned number(std::string_view arg, unsigned min = 1,
                       unsigned max = std::numeric_limits<unsigned>::max()) {
    unsigned value;
    const auto end    = arg.data() + arg.size();
    const auto parsed = std::from_chars(arg.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end || value < min || value > max)
        throw std::invalid_argument("invalid number " + std::string(arg));
    return value;
}
}  // namespace experiment
