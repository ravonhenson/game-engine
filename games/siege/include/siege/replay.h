#pragma once

#include <istream>
#include <string>

#include "siege/world.h"

namespace siege {
// A BREACH1 stream is borrowed for the duration of playback. The caller owns the world.
class Replay {
public:
    explicit Replay(std::istream& stream);
    unsigned players() const { return count_; }
    unsigned ticks() const { return length_; }
    unsigned seed() const { return seed_; }
    std::uint64_t advance(World& world);
    // Borrow the last verified input batch until the next advance.
    std::span<const Movement> inputs() const { return decoded_; }

private:
    std::istream& in_;
    unsigned count_, length_, seed_;
    std::vector<Movement> decoded_;
    std::string codes_;
};
}  // namespace siege
