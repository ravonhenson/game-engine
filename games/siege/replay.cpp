#include "siege/replay.h"

#include <charconv>
#include <stdexcept>

namespace siege {
Replay::Replay(std::istream& stream) : in_(stream) {
    auto field = [&](unsigned& value) {
        std::string text;
        if (!(in_ >> text)) return false;
        const char* end   = text.data() + text.size();
        const auto result = std::from_chars(text.data(), end, value);
        return result.ec == std::errc{} && result.ptr == end;
    };
    std::string magic;
    if (!(in_ >> magic) || magic != "BREACH1" || !field(count_) || !field(length_) || !field(seed_))
        throw std::runtime_error("invalid replay header or unreadable file");
    if (!count_ || count_ > max_players || !length_)
        throw std::runtime_error("expected positive ticks and 1..8192 players");
    decoded_.resize(count_);
}

std::uint64_t Replay::advance(World& world) {
    const auto index = world.tick() + 1;
    std::uint64_t recorded, expected;
    in_.width(count_ + 1);
    if (index > length_ || !(in_ >> codes_ >> recorded >> expected) || codes_.size() != count_ ||
        recorded != index)
        throw std::runtime_error("invalid replay at tick " + std::to_string(index));
    for (unsigned i = 0; i < count_; ++i) {
        const int code = codes_[i] - '0';
        if (code < 0 || code > 8) throw std::runtime_error("invalid movement code");
        decoded_[i] = {i + 1, code % 3 - 1, code / 3 - 1};
    }
    if (!world.step(decoded_)) throw std::runtime_error("rejected tick input");
    const auto checksum = world.checksum();
    if (checksum != expected)
        throw std::runtime_error("checksum mismatch at tick " + std::to_string(index));
    if (index == length_ && (!(in_ >> std::ws).eof() || in_.bad()))
        throw std::runtime_error("trailing replay data");
    return checksum;
}
}  // namespace siege
