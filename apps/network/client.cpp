#include "client.h"

#include <iostream>
#include <queue>
#include <random>

#include "clock_sync.h"
#include "delivery.h"
#include "siege/replay.h"

namespace experiment {
namespace {
using namespace siege;

struct Reference {
    std::vector<Movement> commands;
    std::uint64_t checksum;
};

struct Deferred {
    Time due;
    std::size_t client;
    Bytes bytes;
    bool operator<(const Deferred& other) const { return due > other.due; }
};

// Validate the recording once before joining. During the run, each endpoint
// reconstructs exclusively from UDP. The reference only drives inputs and checks.
class Clients {
public:
    Clients(const ClientOptions& opt, Replay& replay, ClientView* view)
        : opt_(opt),
          roster_(replay.players()),
          count_(opt.count ? opt.count : (opt.player ? 1 : roster_)),
          first_(opt.player ? opt.player : 1),
          server_{opt.server.value_or(engine::udp::loopback), opt.port},
          sockets_(count_,
                   {server_.address == engine::udp::loopback ? engine::udp::loopback : 0, 0}),
          view_(view) {
        send_elapsed_.reserve(replay.ticks());
        World world(roster_);
        while (world.tick() < replay.ticks()) {
            const auto checksum = replay.advance(world);
            const auto moves    = replay.inputs().subspan(first_ - 1, count_);
            reference_.push_back({{moves.begin(), moves.end()}, checksum});
            received_.emplace_back(count_, 0);
        }
    }

    int run() {
        if (!join()) return 0;
        std::optional<World> reference_world;
        if (view_) {
            reference_world.emplace(roster_);
            view_->begin(local_start_, reference_world->snapshot());
        }
        for (unsigned i = 0; i < count_; ++i)
            assemblers_.emplace_back(session_, roster_);
        // Open-loop offered load. A delayed snapshot cannot delay later inputs.
        for (Tick t = 1; t <= reference_.size(); ++t) {
            const auto due     = cutoff(local_start_, t);
            const auto send_at = due - opt_.lead * 1'000'000 / tick_rate;
            pump(send_at);
            if (view_ && view_->cancelled()) return 0;
            auto& frame = reference_[t - 1];
            if (view_) {
                auto& local = frame.commands[view_->player - 1];
                local       = view_->command(t, local);
                if (local.id != view_->player) throw std::logic_error("player ID changed");
            }
            for (unsigned i = 0; i < count_; ++i)
                sockets_.send(i, server_, encode(Input{session_, t, frame.commands[i]}));
            const auto sent = now();
            send_elapsed_.push_back(sent - send_at);
            if (sent >= due) ++late_sends_;
            if (reference_world) {
                // Recompute the independent oracle from exactly the commands sent.
                if (!reference_world->step(frame.commands))
                    throw std::logic_error("invalid commands");
                frame.checksum = reference_world->checksum();
            }
        }
        pump(cutoff(local_start_, reference_.size() + retries + 2));
        return report();
    }

private:
    ClientOptions opt_;
    unsigned roster_, count_, first_;
    Endpoint server_;
    SocketSet sockets_;
    ClientView* view_;
    std::vector<Reference> reference_;
    std::vector<std::vector<Time>> received_;
    std::vector<Assembler> assemblers_;
    std::priority_queue<Deferred> delayed_;
    Time session_{}, local_start_{}, uncertainty_{};
    std::vector<Time> send_elapsed_;
    unsigned late_sends_{}, clamped_{};
    Policy policy_{};
    std::uint64_t mismatches_{}, duplicates_{};

    bool join() {
        const auto nonce = now();
        std::vector<bool> connected(count_);
        unsigned waiting = count_;
        while (waiting) {
            if (view_ && view_->cancelled()) return false;
            if (now() >= nonce + timeout) throw std::runtime_error("timed out waiting for start");
            for (unsigned i = 0; i < count_; ++i) {
                if (connected[i]) continue;
                Join j{nonce, first_ + i, roster_, unsigned(reference_.size())};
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
                if ((session_ && (s->session != session_ || s->policy != policy_)) ||
                    (!opt_.server &&
                     (s->session < nonce || s->session > nonce + timeout + 1'000'000)) ||
                    s->session > missing - cutoff(0, reference_.size() + retries + 2) - timeout)
                    throw std::runtime_error("inconsistent start");
                session_                 = s->session;
                policy_                  = s->policy;
                connected[packet->local] = true;
                --waiting;
            }
        }
        local_start_ = session_;
        if (opt_.server) synchronize();
        return true;
    }

    // Only the first socket needs to sample the worker's shared monotonic clock.
    // Use the tightest round trip so a queued packet cannot dominate the estimate.
    void synchronize() {
        std::optional<StartWindow> best;
        for (unsigned i = 0; i < 5; ++i) {
            ClockProbe probe{session_, first_, now()};
            sockets_.send(0, server_, encode(probe));
            while (auto packet = sockets_.receive_until(probe.client_send + 20'000)) {
                if (packet->from != server_ || packet->local != 0) continue;
                const auto msg    = decode(packet->bytes);
                const auto* reply = msg ? std::get_if<ClockReply>(&*msg) : nullptr;
                if (!reply || reply->probe != probe) continue;
                auto sample = start_window(*reply, packet->received);
                if (sample && (!best || sample->width() < best->width())) best = sample;
                break;
            }
        }
        if (!best) throw std::runtime_error("no usable server clock reply");
        const auto lead = opt_.lead * 1'000'000 / tick_rate;
        if (best->earliest <= now() + lead || best->uncertainty() >= lead)
            throw std::runtime_error("insufficient input lead after clock sampling");
        local_start_ = best->midpoint();
        uncertainty_ = best->uncertainty();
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
            if (!part || part->session != session_ || part->players != roster_ ||
                part->tick > reference_.size() ||
                (!opt_.server && packet->received < cutoff(local_start_, part->tick)))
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
        auto& arrival = received_[part.tick - 1][i];
        if (!arrival) {
            const auto state = assemblers_[i].receive(part);
            if (!state) return;
            const auto verified = now();
            const auto due      = cutoff(local_start_, part.tick);
            // Keep trace timestamps on the server timeline. Clock uncertainty
            // can place a real receipt slightly ahead of its estimated cutoff.
            if (verified < due) ++clamped_;
            arrival = cutoff(session_, part.tick) + (std::max(due, verified) - due);
            if (part.checksum != reference_[state->tick - 1].checksum) {
                ++mismatches_;
            } else if (view_ && first_ + i == view_->player) {
                view_->verified(state, verified);
            }
        } else {
            ++duplicates_;
            if (part.index) return;
        }
        sockets_.send(i, server_, encode(Ack{session_, part.tick, PlayerId(first_ + i)}));
    }

    int report() {
        if (!opt_.trace.empty()) {
            auto out = output(opt_.trace);
            out << "tick,player,cutoff_us,verified_us\n";
            for (Tick t = 1; t <= received_.size(); ++t)
                for (unsigned i = 0; i < count_; ++i)
                    out << t << ',' << first_ + i << ',' << cutoff(session_, t) << ','
                        << received_[t - 1][i] << '\n';
            out.close();
        }
        DeliveryReport scores(session_, received_);
        const auto expected = Tick(count_) * reference_.size();
        std::cout << "client policy=" << name(policy_) << " clients=" << count_
                  << " first=" << first_ << " roster=" << roster_ << " session=" << session_
                  << " checksum=" << reference_.back().checksum
                  << " clock_uncertainty_us=" << uncertainty_ << " clamped=" << clamped_
                  << " send_p99_us=" << p99(send_elapsed_) << " late_send_batches=" << late_sends_
                  << " ticks=" << reference_.size() << " mismatches=" << mismatches_
                  << " duplicates=" << duplicates_
                  << " remote_updates=" << (expected - scores.exact.absent) * (roster_ - 1) << "/"
                  << expected * (roster_ - 1) << '\n';
        auto show = [](const char* label, Score& score) {
            std::cout << label << " missing=" << score.absent << " late=" << score.late
                      << " recipient_p99_us=" << p99(score.recipients)
                      << " whole_p99_us=" << p99(score.whole) << '\n';
        };
        show("exact", scores.exact);
        show("convergence", scores.convergence);
        const auto& required = policy_ == Policy::strict ? scores.exact : scores.convergence;
        return mismatches_ || required.absent ? 1 : 0;
    }
};
}  // namespace

int run_clients(const ClientOptions& opt, ClientView* view) {
    std::ifstream in(opt.replay);
    Replay replay(in);
    if ((opt.count && !opt.player) || opt.player > replay.players() ||
        (opt.count && opt.count > replay.players() - opt.player + 1))
        throw std::invalid_argument("expected --player FIRST [--count N] within the roster");
    if (opt.server && !private_address(*opt.server))
        throw std::invalid_argument("expected a private server address");
    if (view && (opt.player || !view->player || view->player > replay.players()))
        throw std::invalid_argument("live view requires the full roster and a valid player");
    if (opt.lead < 1 || opt.lead >= input_window || opt.delay > 30'000 ||
        opt.jitter > 30'000 - opt.delay)
        throw std::invalid_argument("invalid lead or downstream delay");
    return Clients(opt, replay, view).run();
}
}  // namespace experiment
