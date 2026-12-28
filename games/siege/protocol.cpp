#include "siege/protocol.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <utility>

namespace siege::wire {
namespace {
enum Kind : std::uint8_t { join = 1, start, input, ack, probe = 6, reply };
Bytes begin(std::uint8_t kind) {
    return {'S', 'G', 1, kind};
}
void put(Bytes& out, std::uint64_t value, unsigned width) {
    while (width)
        out.push_back(std::uint8_t(value >> (--width * 8)));
}
// Callers check the fixed header size and exact payload length before reading.
struct Reader {
    std::span<const std::uint8_t> bytes;
    std::uint64_t get(unsigned width) {
        std::uint64_t result = 0;
        for (auto b : bytes.first(width))
            result = result * 256 + b;
        bytes = bytes.subspan(width);
        return result;
    }
    std::uint32_t word() { return std::uint32_t(get(4)); }
};
constexpr int bound   = half_extent - diameter / 2;
constexpr int grid_mm = 5;
static_assert(bound / grid_mm <= INT16_MAX);

struct Layout {
    unsigned capacity, stride;
    unsigned groups(unsigned n) const { return (n + capacity - 1) / capacity; }
};
constexpr Layout layout(SnapshotFormat format, Tick tick) {
    switch (format) {
        case SnapshotFormat::full32: return {group_size, 8};
        case SnapshotFormat::grid16: return {2 * group_size, 4};
        case SnapshotFormat::grid16_fixed: return {group_size, 4};
        case SnapshotFormat::delta8:
            return baseline_tick(tick) ? Layout{4 * group_size, 2} : Layout{2 * group_size, 4};
    }
    return {};
}
int grid_coordinate(int mm) {
    // Siege currently moves by 35 or 50 mm from spawns on this grid.
    // Reject a changed simulation contract before silently rounding positions.
    if (mm < -bound || mm > bound || mm % grid_mm)
        throw std::invalid_argument("position outside the 5 mm snapshot grid");
    return mm / grid_mm;
}
std::uint8_t delta(int mm, int base) {
    const int d = grid_coordinate(mm) - grid_coordinate(base);
    if (d < INT8_MIN || d > INT8_MAX) throw std::invalid_argument("snapshot delta out of range");
    return std::uint8_t(d);
}
bool valid(const Fragment& p) {
    const auto spec = layout(p.format, p.tick);
    return spec.capacity && p.session && p.tick && p.players && p.players <= max_players &&
           p.index < spec.groups(p.players) &&
           p.positions.size() ==
               spec.stride * std::min(spec.capacity, p.players - p.index * spec.capacity);
}
}  // namespace

Bytes encode(Join j) {
    auto out = begin(join);
    put(out, j.nonce, 8);
    put(out, j.id, 4);
    put(out, j.players, 4);
    put(out, j.ticks, 4);
    return out;
}
Bytes encode(Start s) {
    auto out = begin(start);
    put(out, s.nonce, 8);
    put(out, s.id, 4);
    put(out, s.session, 8);
    put(out, std::uint8_t(s.policy), 1);
    return out;
}
Bytes encode(Input i) {
    if (i.move.dx < -1 || i.move.dx > 1 || i.move.dz < -1 || i.move.dz > 1)
        throw std::invalid_argument("invalid movement");
    auto out = begin(input);
    put(out, i.session, 8);
    put(out, i.tick, 8);
    put(out, i.move.id, 4);
    put(out, (i.move.dx + 1) + 3 * (i.move.dz + 1), 1);
    return out;
}
Bytes encode(Ack a) {
    auto out = begin(ack);
    put(out, a.session, 8);
    put(out, a.tick, 8);
    put(out, a.id, 4);
    return out;
}
Bytes encode(ClockProbe p) {
    auto out = begin(probe);
    put(out, p.session, 8);
    put(out, p.id, 4);
    put(out, p.client_send, 8);
    return out;
}
Bytes encode(ClockReply r) {
    auto out = encode(r.probe);
    out[3]   = reply;
    put(out, r.server_receive, 8);
    put(out, r.server_send, 8);
    return out;
}

std::vector<Bytes> encode(Time session, const Snapshot& snapshot, SnapshotFormat format,
                          const Snapshot* baseline) {
    const auto spec = layout(format, snapshot.tick);
    if (spec.stride == 2 && (!baseline || baseline->tick != baseline_tick(snapshot.tick) ||
                             baseline->players.size() != snapshot.players.size()))
        throw std::invalid_argument("missing or mismatched delta baseline");
    if (!spec.capacity || !session || !snapshot.tick || snapshot.players.empty() ||
        snapshot.players.size() > max_players)
        throw std::invalid_argument("invalid snapshot");
    const auto count    = unsigned(snapshot.players.size());
    const auto checksum = state_checksum(snapshot.tick, snapshot.players);
    std::vector<Bytes> packets;
    packets.reserve(spec.groups(count));
    for (unsigned first = 0; first < count; first += spec.capacity) {
        auto& out = packets.emplace_back(begin(std::uint8_t(format)));
        out.reserve(34 + spec.stride * spec.capacity);
        put(out, session, 8);
        put(out, snapshot.tick, 8);
        put(out, checksum, 8);
        put(out, count, 4);
        put(out, first / spec.capacity, 2);
        for (unsigned i = first; i < std::min(first + spec.capacity, count); ++i) {
            const auto& p = snapshot.players[i];
            if (p.id != i + 1) throw std::invalid_argument("unordered roster");
            if (format == SnapshotFormat::full32) {
                put(out, std::uint32_t(p.x), 4);
                put(out, std::uint32_t(p.z), 4);
            } else if (spec.stride == 2) {
                const auto& base = baseline->players[i];
                if (base.id != p.id) throw std::invalid_argument("unordered baseline roster");
                put(out, delta(p.x, base.x), 1);
                put(out, delta(p.z, base.z), 1);
            } else {
                put(out, grid_coordinate(p.x), 2);
                put(out, grid_coordinate(p.z), 2);
            }
        }
    }
    return packets;
}

std::optional<Message> decode(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 4 || bytes[0] != 'S' || bytes[1] != 'G' || bytes[2] != 1) return {};
    Reader r{bytes.subspan(4)};
    switch (bytes[3]) {
        case join: {
            if (bytes.size() != 24) return {};
            Join j{r.get(8), r.word(), r.word(), r.word()};
            if (!j.nonce || !j.id || j.id > j.players || j.players > max_players || !j.ticks)
                return {};
            return j;
        }
        case start: {
            if (bytes.size() != 25) return {};
            Start s{r.get(8), r.word(), r.get(8), Policy(r.get(1))};
            if (!s.nonce || !s.id || !s.session || s.policy > Policy::eventual) return {};
            return s;
        }
        case input: {
            if (bytes.size() != 25) return {};
            Input i{r.get(8), r.get(8), {r.word()}};
            const int code = int(r.get(1));
            if (!i.session || !i.tick || !i.move.id || code > 8) return {};
            i.move.dx = code % 3 - 1;
            i.move.dz = code / 3 - 1;
            return i;
        }
        case ack: {
            if (bytes.size() != 24) return {};
            Ack a{r.get(8), r.get(8), r.word()};
            if (!a.session || !a.tick || !a.id) return {};
            return a;
        }
        case probe:
        case reply: {
            if (bytes.size() != (bytes[3] == probe ? 24u : 40u)) return {};
            ClockProbe p{r.get(8), r.word(), r.get(8)};
            if (!p.session || !p.id || p.id > max_players || !p.client_send) return {};
            if (bytes[3] == probe) return p;
            ClockReply response{p, r.get(8), r.get(8)};
            if (!response.server_receive || response.server_send < response.server_receive)
                return {};
            return response;
        }
        case std::uint8_t(SnapshotFormat::full32):
        case std::uint8_t(SnapshotFormat::delta8):
        case std::uint8_t(SnapshotFormat::grid16):
        case std::uint8_t(SnapshotFormat::grid16_fixed): {
            if (bytes.size() < 34) return {};
            Fragment p{r.get(8),
                       r.get(8),
                       r.get(8),
                       r.word(),
                       unsigned(r.get(2)),
                       r.bytes,
                       SnapshotFormat(bytes[3])};
            if (!valid(p)) return {};
            return p;
        }
        default: return {};
    }
}

InputBuffer::InputBuffer(Time session, unsigned players) : session_(session), batch_(players) {
    for (auto& slot : slots_)
        slot.resize(players);
}
bool InputBuffer::accept(const Input& i, Time received) {
    const auto& m = i.move;
    if (i.session != session_ || !m.id || m.id > batch_.size() || m.dx < -1 || m.dx > 1 ||
        m.dz < -1 || m.dz > 1 || i.tick < next_ || i.tick - next_ >= input_window ||
        received >= cutoff(session_, i.tick))
        return false;
    auto& entry = slots_[i.tick % input_window][m.id - 1];
    if (entry.received) return false;
    entry = {m, received};
    return true;
}
std::span<const Movement> InputBuffer::seal() {
    auto& slot = slots_[next_++ % input_window];
    missing_   = 0;
    first_.reset();
    for (unsigned i = 0; i < batch_.size(); ++i) {
        auto& entry = slot[i];
        if (!entry.received) {
            ++missing_;
            batch_[i] = Movement{i + 1};
            continue;
        }
        if (!first_ || *entry.received < *first_) first_ = entry.received;
        batch_[i] = entry.move;
        entry.received.reset();
    }
    return batch_;
}

bool Assembler::verified(const Fragment& p) const {
    const auto& slot = slots_[p.tick % slots_.size()];
    return p.tick == slot.state.tick && slot.verified && p.format == slot.format &&
           p.checksum == slot.checksum && p.session == session_ && p.players == players_ &&
           valid(p);
}

PublishedSnapshot Assembler::receive(const Fragment& p) {
    if (!valid(p) || p.session != session_ || p.players != players_) return {};
    const auto spec      = layout(p.format, p.tick);
    const Snapshot* base = nullptr;
    if (spec.stride == 2) {
        const auto tick = baseline_tick(p.tick);
        base            = anchors_[anchor_slot(tick)].get();
        // Leave the slot untouched. A repair can succeed once the anchor arrives.
        if (!base || base->tick != tick) return {};
    }
    auto& slot = slots_[p.tick % slots_.size()];
    if (p.tick < slot.state.tick) return {};
    if (p.tick != slot.state.tick) {
        slot.state.tick = p.tick;
        slot.state.players.resize(players_);
        slot.checksum  = p.checksum;
        slot.format    = p.format;
        slot.remaining = spec.groups(players_);
        slot.verified  = false;
        slot.seen.assign(slot.remaining, false);
    }
    if (slot.format != p.format || slot.checksum != p.checksum || slot.seen[p.index]) return {};
    Reader r{p.positions};
    auto coordinate = [&](int origin) -> int {
        if (base) return origin + std::int8_t(r.get(1)) * grid_mm;
        if (p.format == SnapshotFormat::full32) return std::int32_t(r.word());
        return std::int16_t(r.get(2)) * grid_mm;
    };
    for (unsigned i = p.index * spec.capacity; !r.bytes.empty(); ++i) {
        const int x = coordinate(base ? base->players[i].x : 0);
        const int z = coordinate(base ? base->players[i].z : 0);
        if (x < -bound || x > bound || z < -bound || z > bound) return {};
        slot.state.players[i] = {i + 1, x, z};
    }
    slot.seen[p.index] = true;
    if (--slot.remaining) return {};
    if (state_checksum(p.tick, slot.state.players) != slot.checksum)
        throw std::runtime_error("corrupt snapshot at tick " + std::to_string(p.tick));
    auto verified = std::make_shared<const Snapshot>(std::move(slot.state));
    slot.verified = true;
    if (p.format == SnapshotFormat::delta8 && is_anchor(p.tick)) {
        auto& anchor = anchors_[anchor_slot(p.tick)];
        if (!anchor || anchor->tick < p.tick) anchor = verified;
    }
    if (!latest_ || p.tick > latest_->tick) {
        previous_ = latest_ && p.tick - latest_->tick == 1 ? latest_ : nullptr;
        latest_   = verified;
    } else if (latest_->tick - p.tick == 1) {
        previous_ = verified;
    }
    return verified;
}
}  // namespace siege::wire
