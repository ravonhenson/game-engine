#include "session.h"

#include <queue>
#include <random>

#include "siege/replication.h"

namespace experiment {
namespace {
using namespace siege;

struct Deferred {
    Time due;
    std::size_t client;
    Bytes bytes;
    bool operator<(const Deferred& other) const { return due > other.due; }
};

class Session {
public:
    Session(const ConnectionOptions& opt, unsigned roster, unsigned ticks, PlayerId first,
            unsigned count, SessionDriver& driver)
        : opt_(opt),
          roster_(roster),
          ticks_(ticks),
          first_(first),
          count_(count),
          driver_(driver),
          server_{opt.server.value_or(engine::udp::loopback), opt.port},
          sockets_(count,
                   {server_.address == engine::udp::loopback ? engine::udp::loopback : 0, 0}) {}

    std::optional<SessionStats> run() {
        if (!join()) return {};
        replicas_.reserve(count_);
        for (unsigned i = 0; i < count_; ++i)
            replicas_.emplace_back(stats_.session, first_ + i, roster_, ticks_);
        driver_.begin(stats_.session, stats_.local_start);
        const Usage start;
        // Open-loop offered load. A delayed snapshot cannot delay later inputs.
        for (Tick t = 1; t <= ticks_; ++t) {
            const auto due     = cutoff(stats_.local_start, t);
            const auto send_at = due - opt_.lead * 1'000'000 / tick_rate;
            pump(send_at);
            if (driver_.cancelled()) return {};
            Backlog queue;
            if (driver_.measure_backlog()) {
                const auto at     = now();
                const auto oldest = delayed_.empty() ? at : delayed_.top().due;
                queue             = {delayed_.size(), at - std::min(at, oldest)};
            }
            const auto batch = driver_.commands(t);
            if (batch.size() != count_) throw std::logic_error("wrong client command count");
            for (unsigned i = 0; i < count_; ++i)
                sockets_.send(i, server_, encode(replicas_[i].input(t, batch[i])));
            driver_.sent(t, now() - send_at, queue);
        }
        pump(cutoff(stats_.local_start, Tick(ticks_) + retries + 2));
        stats_.usage = Usage().since(start);
        if (opt_.check_clock) stats_.closing = probe_clock(true);
        stats_.receive_bytes = sockets_.receive_buffer_bytes();
        return stats_;
    }

private:
    const ConnectionOptions& opt_;
    unsigned roster_, ticks_, first_, count_;
    SessionDriver& driver_;
    Endpoint server_;
    SocketSet sockets_;
    std::vector<Replica> replicas_;
    std::priority_queue<Deferred> delayed_;
    SessionStats stats_;

    bool join() {
        const auto nonce = now();
        std::vector<bool> connected(count_);
        unsigned waiting = count_;
        while (waiting) {
            if (driver_.cancelled()) return false;
            if (now() >= nonce + timeout) throw std::runtime_error("timed out waiting for start");
            for (unsigned i = 0; i < count_; ++i) {
                if (connected[i]) continue;
                Join j{nonce, first_ + i, roster_, ticks_};
                sockets_.send(i, server_, encode(j));
            }
            const auto retry = now() + 50'000;
            while (waiting) {
                auto packet = sockets_.receive_until(retry);
                if (!packet) break;
                if (packet->from != server_ || connected[packet->local]) continue;
                const auto msg = decode(packet->bytes);
                const auto* s  = msg ? std::get_if<Start>(&*msg) : nullptr;
                if (!s || s->id != first_ + packet->local || s->nonce != nonce) continue;
                if ((stats_.session &&
                     (s->session != stats_.session || s->policy != stats_.policy)) ||
                    (!opt_.server &&
                     (s->session < nonce || s->session > nonce + timeout + 1'000'000)) ||
                    s->session > missing - cutoff(0, Tick(ticks_) + retries + 2) - timeout)
                    throw std::runtime_error("inconsistent start");
                stats_.session           = s->session;
                stats_.policy            = s->policy;
                connected[packet->local] = true;
                --waiting;
            }
        }
        stats_.local_start = stats_.session;
        if (opt_.server) synchronize();
        return true;
    }

    // Only the first socket needs to sample the worker's shared monotonic clock.
    // Use the tightest round trip so a queued packet cannot dominate the estimate.
    std::optional<StartWindow> probe_clock(bool closing) {
        std::optional<StartWindow> best;
        for (unsigned i = 0; i < 5; ++i) {
            ClockProbe probe{stats_.session, first_, now()};
            sockets_.send(0, server_, encode(probe));
            while (auto packet = sockets_.receive_until(probe.client_send + 20'000)) {
                if (packet->from != server_ || packet->local != 0) continue;
                const auto msg    = decode(packet->bytes);
                const auto* reply = msg ? std::get_if<ClockReply>(&*msg) : nullptr;
                if (!reply || reply->probe != probe) continue;
                auto sample = closing ? closing_window(*reply, packet->received)
                                      : start_window(*reply, packet->received);
                if (sample && (!best || sample->width() < best->width())) best = sample;
                break;
            }
        }
        return best;
    }

    void synchronize() {
        auto best = probe_clock(false);
        if (!best) throw std::runtime_error("no usable server clock reply");
        const auto lead = opt_.lead * 1'000'000 / tick_rate;
        if (best->earliest <= now() + lead || best->uncertainty() >= lead)
            throw std::runtime_error("insufficient input lead after clock sampling");
        stats_.local_start = best->midpoint();
        stats_.uncertainty = best->uncertainty();
    }

    void pump(Time deadline) {
        while (now() < deadline) {
            if (!delayed_.empty() && delayed_.top().due <= now()) {
                const auto& packet = delayed_.top();
                const auto msg     = decode(packet.bytes);
                deliver(packet.client, std::get<Fragment>(*msg));
                delayed_.pop();
                continue;
            }
            const auto wake = delayed_.empty() ? deadline : std::min(deadline, delayed_.top().due);
            auto packet     = sockets_.receive_until(wake);
            if (!packet || packet->from != server_) continue;
            const auto msg   = decode(packet->bytes);
            const auto* part = msg ? std::get_if<Fragment>(&*msg) : nullptr;
            if (!part || part->session != stats_.session || part->players != roster_ ||
                part->tick > ticks_ ||
                (!opt_.server && packet->received < cutoff(stats_.local_start, part->tick)))
                continue;
            // Stable per logical fragment across policies, independent of arrival order.
            auto delay = opt_.delay;
            if (opt_.jitter) {
                std::minstd_rand rng(1 + part->tick * 7919 + (first_ + packet->local) * 347 +
                                     part->index);
                delay += rng() % (opt_.jitter + 1);
            }
            if (delay) {
                delayed_.push({packet->received + delay,
                               packet->local,
                               {packet->bytes.begin(), packet->bytes.end()}});
            } else
                deliver(packet->local, *part);
        }
    }

    void deliver(std::size_t i, const Fragment& part) {
        if (stats_.format && part.format != *stats_.format)
            throw std::runtime_error("snapshot format changed during session");
        stats_.format = part.format;
        auto receipt  = replicas_[i].receive(part);
        if (receipt.state) {
            const auto verified = now();
            ++stats_.verified;
            if (part.tick == ticks_) {
                if (stats_.final_receipts && stats_.final_checksum != part.checksum)
                    throw std::runtime_error("divergent final snapshots");
                stats_.final_checksum = part.checksum;
                ++stats_.final_receipts;
            }
            driver_.verified(i, std::move(receipt.state), part.checksum, verified);
        }
        if (receipt.duplicate) ++stats_.duplicates;
        if (receipt.ack) sockets_.send(i, server_, encode(*receipt.ack));
    }
};
}  // namespace

std::optional<SessionStats> run_session(const ConnectionOptions& opt, unsigned roster,
                                        unsigned ticks, PlayerId first, unsigned count,
                                        SessionDriver& driver) {
    if (!ticks || !roster || roster > max_players || !first || first > roster || !count ||
        count > roster - first + 1)
        throw std::invalid_argument("invalid client session roster or duration");
    if (opt.server && !private_address(*opt.server))
        throw std::invalid_argument("expected a private server address");
    if (opt.check_clock && !opt.server)
        throw std::invalid_argument("--check-clock 1 requires an explicit --server");
    if (opt.lead < 1 || opt.lead >= input_window || opt.delay > 30'000 ||
        opt.jitter > 30'000 - opt.delay)
        throw std::invalid_argument("invalid lead or downstream delay");
    return Session(opt, roster, ticks, first, count, driver).run();
}
}  // namespace experiment
