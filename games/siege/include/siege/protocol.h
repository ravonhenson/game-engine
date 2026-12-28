#pragma once
#include <array>
#include <optional>
#include <string_view>
#include <variant>

#include "siege/world.h"

namespace siege::wire {
using Bytes = std::vector<std::uint8_t>;
using Tick  = std::uint64_t;
using Time  = std::uint64_t;  // Monotonic microseconds, relative to the named host.

// The first cutoff is also the session ID. Tick 1 produces the first network snapshot.
inline Time cutoff(Time start, Tick tick) {
    return start + (tick - 1) * 1'000'000 / tick_rate;
}
inline constexpr unsigned input_window = 4, retries = 2;
inline constexpr unsigned group_size = 144;
// Values are the snapshot message kinds on the wire. The fixed-size control
// holds the number of player positions per fragment at the original 144.
enum class SnapshotFormat : std::uint8_t { full32 = 5, grid16 = 8, grid16_fixed = 9, delta8 = 10 };
constexpr std::string_view format_name(SnapshotFormat format) {
    switch (format) {
        case SnapshotFormat::full32: return "full32";
        case SnapshotFormat::grid16: return "grid16";
        case SnapshotFormat::grid16_fixed: return "grid16-fixed";
        case SnapshotFormat::delta8: return "delta8";
    }
    return "unknown";
}
enum class Policy : std::uint8_t { strict, eventual };

// Absolute anchors at 1, 11, 21, ... become usable after the strict ACK window.
// During a handover, keep using the preceding anchor. Ticks 2 and 3 stand alone.
inline constexpr unsigned anchor_period = 10;
constexpr bool is_anchor(Tick tick) {
    return tick && (tick - 1) % anchor_period == 0;
}
constexpr Tick baseline_tick(Tick tick) {
    if (tick <= retries + 1 || is_anchor(tick)) return 0;
    return 1 + (tick - retries - 2) / anchor_period * anchor_period;
}
constexpr unsigned anchor_slot(Tick tick) {
    return unsigned((tick - 1) / anchor_period % 2);
}

struct Join {
    Time nonce;
    PlayerId id;
    unsigned players, ticks;
};
struct Start {
    Time nonce;
    PlayerId id;
    Time session;
    Policy policy;
};
struct Input {
    Time session;
    Tick tick;
    Movement move;
};
struct Ack {
    Time session;
    Tick tick;
    PlayerId id;
};
struct ClockProbe {
    Time session;
    PlayerId id;
    Time client_send;
    bool operator==(const ClockProbe&) const = default;
};
struct ClockReply {
    ClockProbe probe;
    Time server_receive, server_send;
};
struct Fragment {
    Time session;
    Tick tick;
    std::uint64_t checksum;
    unsigned players, index;
    std::span<const std::uint8_t> positions;
    SnapshotFormat format = SnapshotFormat::full32;
};
using Message = std::variant<Join, Start, Input, Ack, Fragment, ClockProbe, ClockReply>;

Bytes encode(Join join);
Bytes encode(Start start);
Bytes encode(Input input);
Bytes encode(Ack ack);
Bytes encode(ClockProbe probe);
Bytes encode(ClockReply reply);
std::vector<Bytes> encode(Time session, const Snapshot& snapshot,
                          SnapshotFormat format    = SnapshotFormat::full32,
                          const Snapshot* baseline = nullptr);
// A decoded fragment borrows the bytes until consumed.
std::optional<Message> decode(std::span<const std::uint8_t> bytes);

// One command per player per tick. The first valid command wins.
class InputBuffer {
public:
    InputBuffer(Time session, unsigned players);
    [[nodiscard]] bool accept(const Input& input, Time received);
    // Missing inputs become neutral. The returned batch is valid until the next seal.
    std::span<const Movement> seal();
    unsigned missing() const { return missing_; }
    std::optional<Time> first_received() const { return first_; }

private:
    struct Pending {
        Movement move{};
        std::optional<Time> received;
    };
    Time session_;
    Tick next_ = 1;
    std::array<std::vector<Pending>, input_window> slots_;
    std::vector<Movement> batch_;
    unsigned missing_ = 0;
    std::optional<Time> first_;
};

// Reassemble independently across ticks. Publish only a complete, verified state.
class Assembler {
public:
    Assembler(Time session, unsigned players) : session_(session), players_(players) {}
    [[nodiscard]] PublishedSnapshot receive(const Fragment& part);
    // Only completed slots still in the assembly window can trigger a repeat ACK.
    [[nodiscard]] bool verified(const Fragment& part) const;
    // Late repairs are still returned for accounting. They never rewind the replica.
    [[nodiscard]] PublishedSnapshot latest() const { return latest_; }
    [[nodiscard]] PublishedSnapshot previous() const { return previous_; }

private:
    struct Partial {
        Snapshot state;
        SnapshotFormat format{};
        std::uint64_t checksum{};
        std::vector<bool> seen;
        unsigned remaining{};
        bool verified{};
    };
    Time session_;
    unsigned players_;
    std::array<Partial, retries + 2> slots_;
    std::array<PublishedSnapshot, 2> anchors_;
    PublishedSnapshot latest_, previous_;
};
}  // namespace siege::wire
