#include "siege/match.h"

#include <algorithm>
#include <stdexcept>

namespace siege {
namespace {
std::vector<Player> roster(PlayerId count) {
    if (count < 2 || count > Match::limit || count % 2)
        throw std::invalid_argument("expected two equal companies of 1 to 256 fighters");
    auto players = spawn_state(count).players;
    for (auto& p : players) {
        const int slot   = int(p.id - 1) / 2;
        const int column = slot % 16;
        const int row    = slot / 16;
        p.x              = (column % 2 ? -1 : 1) * (375 + 900 * (column / 2));
        p.z              = (p.id % 2 ? -1 : 1) * (2500 + 1220 * row + 125 * (column % 5));
    }
    return players;
}

// Send pairs down the same lane. Stagger the supporting ranks' withdrawals
// so each company gets a chance to press through the opening.
Movement advance(Player p, std::uint64_t tick) {
    const unsigned rank = (p.id - 1) / 2;
    const int lane      = int(rank % 16);
    const int x         = (lane % 2 ? -1 : 1) * (375 + 450 * (lane / 2));
    const int side      = p.id % 2 ? 1 : -1;
    const bool regroup  = rank && (tick / tick_rate + rank / 16 + p.id % 2 * 4) % 8 >= 6;
    const int z         = side * (regroup ? -4500 : 1500 + int(rank % 4) * 300);
    auto steer          = [](int distance) { return (distance > 25) - (distance < -25); };
    return {p.id, steer(x - p.x), steer(z - p.z)};
}

// A reach shorter than the gap between opposite wall faces still permits a
// diagonal hit around a jamb. Check the segment at both edges of the stone.
bool clear(Player a, Player b) {
    if (a.z > b.z) std::swap(a, b);
    for (int z : {-500, 500}) {
        if (a.z >= z || b.z <= z) continue;
        const int x = a.x * (b.z - z) + b.x * (z - a.z);
        if (std::abs(x) >= gate_half_width * (b.z - a.z)) return false;
    }
    return true;
}

PlayerId nearest(Player a, std::span<const Player> players, std::span<const Fighter> fighters) {
    int best        = 1400 * 1400 + 1;
    PlayerId target = 0;
    // Only ready attackers search, in the local mode's bounded roster.
    for (size_t i = a.id % 2; i < players.size(); i += 2) {
        if (fighters[i].down || fighters[i].shield) continue;
        const auto b = players[i];
        const int dx = b.x - a.x, dz = b.z - a.z;
        if (std::abs(dx) > 1400 || std::abs(dz) > 1400) continue;
        const int distance = dx * dx + dz * dz;
        if (distance < best && clear(a, b)) {
            best   = distance;
            target = b.id;
        }
    }
    return target;
}
}  // namespace

Match::Match(PlayerId count) : world_(roster(count)), inputs_(count), fighters_(count) {
    for (auto p : world_.players())
        fighters_[p.id - 1].health = health(p.id);
}

bool Match::step(std::optional<Order> captain) {
    if (world_.tick() >= duration) return false;
    if (captain && (captain->dx < -1 || captain->dx > 1 || captain->dz < -1 || captain->dz > 1))
        return false;

    for (auto p : world_.players()) {
        auto& f = fighters_[p.id - 1];
        if (f.cooldown) --f.cooldown;
        if (f.hurt) --f.hurt;
        if (f.shield) --f.shield;
        if (f.down && !--f.down) {
            f.health = health(p.id);
            f.shield = shield;
        }
        auto& input = inputs_[p.id - 1];
        if (f.down)
            input = {p.id};
        else if (p.id == 1 && captain)
            input = {p.id, captain->dx, captain->dz};
        else
            input = advance(p, world_.tick());
    }
    if (!world_.step(inputs_)) throw std::logic_error("invalid melee movement");
    published_.reset();

    // Lock all targets before applying any damage. Trading blows on the same
    // tick is possible, and a downed fighter yields just one point.
    for (auto p : world_.players()) {
        auto& f = fighters_[p.id - 1];
        if (f.down || f.cooldown) continue;
        f.target = 0;
        if (p.id == 1 && captain) {
            if (!captain->attack) continue;
        } else if ((world_.tick() + (p.id - 1) / 2) % 6)
            continue;
        f.target = nearest(p, world_.players(), fighters_);
        if (f.target) f.cooldown = swing;
    }
    for (auto p : world_.players()) {
        auto& attacker = fighters_[p.id - 1];
        if (attacker.cooldown != swing) continue;
        auto& victim = fighters_[attacker.target - 1];
        if (victim.down) continue;
        victim.hurt = flash;
        victim.health -= std::min(victim.health, p.id <= 2 ? 2u : 1u);
        if (victim.health == 0) {
            victim.down = recovery;
            ++score_[(p.id - 1) % 2];
            ++attacker.knockdowns;
        }
    }
    return true;
}

std::shared_ptr<const Round> Match::snapshot() const {
    if (!published_)
        published_ = std::make_shared<const Round>(world_.snapshot(), fighters_, score_);
    return published_;
}
}  // namespace siege
