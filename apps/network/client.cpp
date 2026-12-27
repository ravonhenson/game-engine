#include "client.h"

#include <iostream>

#include "delivery.h"
#include "session.h"
#include "siege/replay.h"

namespace experiment {
namespace {
using namespace siege;

struct Reference {
    std::vector<Movement> commands;
    std::uint64_t checksum;
};

// Validate the recording before joining. Only the benchmark needs a full
// receipt matrix and the expected checksum for each tick.
class ReplayDriver final : public SessionDriver {
public:
    ReplayDriver(const ClientOptions& opt, Replay& replay, ClientView* view)
        : opt_(opt),
          roster_(replay.players()),
          count_(opt.count ? opt.count : (opt.player ? 1 : roster_)),
          first_(opt.player ? opt.player : 1),
          view_(view) {
        reference_.reserve(replay.ticks());
        if (!opt.bots) send_elapsed_.reserve(replay.ticks());
        if (!opt.batch_trace.empty()) backlog_.reserve(replay.ticks());
        World world(roster_);
        while (world.tick() < replay.ticks()) {
            const auto checksum = replay.advance(world);
            const auto moves    = replay.inputs().subspan(first_ - 1, count_);
            reference_.push_back({{moves.begin(), moves.end()}, checksum});
            if (!opt.bots) received_.emplace_back(count_, 0);
        }
    }

    int run() {
        const auto ticks = unsigned(reference_.size());
        auto result      = run_session(opt_, roster_, ticks, first_, count_, *this);
        if (!result) return 0;
        if (opt_.bots) {
            // Another process owns the human's commands. No independent
            // recording can predict the authoritative checksums for this match.
            std::cout << "bots first=" << first_ << " clients=" << count_ << " session=" << session_
                      << " verified=" << result->verified << " checksum=" << result->final_checksum
                      << '\n';
            return result->complete(count_, ticks) ? 0 : 1;
        }
        return report(*result);
    }

private:
    const ClientOptions& opt_;
    unsigned roster_, count_, first_;
    ClientView* view_;
    std::vector<Reference> reference_;
    std::vector<std::vector<Time>> received_;
    std::optional<World> reference_world_;
    Time session_{}, local_start_{};
    std::vector<Time> send_elapsed_;
    std::vector<Backlog> backlog_;
    unsigned late_sends_{}, clamped_{}, overrides_{};
    std::uint64_t mismatches_{};

    bool cancelled() const override { return view_ && view_->cancelled(); }
    bool measure_backlog() const override { return !opt_.batch_trace.empty(); }

    void begin(Time session, Time local_start) override {
        session_     = session;
        local_start_ = local_start;
        if (view_) {
            reference_world_.emplace(roster_);
            view_->begin(local_start_, reference_world_->snapshot());
        }
    }

    std::span<const Movement> commands(Tick tick) override {
        auto& frame = reference_[tick - 1];
        if (view_) {
            auto& local = frame.commands[view_->player - 1];
            auto move   = view_->command(tick, local);
            if (move != local) ++overrides_;
            local = move;
        }
        return frame.commands;
    }

    void sent(Tick tick, Time elapsed, Backlog queue) override {
        if (opt_.bots) return;
        if (measure_backlog()) backlog_.push_back(queue);
        send_elapsed_.push_back(elapsed);
        if (elapsed >= opt_.lead * 1'000'000 / tick_rate) ++late_sends_;
        if (reference_world_) {
            auto& frame = reference_[tick - 1];
            if (!reference_world_->step(frame.commands)) throw std::logic_error("invalid commands");
            frame.checksum = reference_world_->checksum();
        }
    }

    void verified(std::size_t i, PublishedSnapshot state, std::uint64_t checksum,
                  Time received) override {
        if (opt_.bots) return;
        const auto due = cutoff(local_start_, state->tick);
        // Translate worker timestamps to the server timeline. Clock uncertainty
        // can place a real receipt slightly ahead of its estimated cutoff.
        if (received < due) ++clamped_;
        received_[state->tick - 1][i] =
            cutoff(session_, state->tick) + (std::max(due, received) - due);
        if (checksum != reference_[state->tick - 1].checksum)
            ++mismatches_;
        else if (view_ && first_ + i == view_->player)
            view_->verified(std::move(state), received);
    }

    int report(const SessionStats& stats) {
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
        if (!opt_.batch_trace.empty()) {
            // DeliveryReport stores whole-tick maxima in reverse tick order.
            // Write before p99() partially sorts the underlying vectors.
            auto out = output(opt_.batch_trace);
            out << "tick,cutoff_us,send_us,queued,overdue_us,whole_us\n";
            for (Tick t = 1; t <= backlog_.size(); ++t) {
                const auto& queue = backlog_[t - 1];
                const auto whole  = scores.exact.whole[backlog_.size() - t];
                out << t << ',' << cutoff(session_, t) << ',' << send_elapsed_[t - 1] << ','
                    << queue.queued << ',' << queue.overdue << ','
                    << (whole == missing ? -1 : std::int64_t(whole)) << '\n';
            }
            out.close();
        }
        const auto expected = Tick(count_) * reference_.size();
        std::cout << "client policy=" << name(stats.policy) << " clients=" << count_
                  << " workload=" << (overrides_ ? "interactive" : "replay") << " first=" << first_
                  << " roster=" << roster_ << " session=" << session_
                  << " snapshot_format=" << (stats.format ? format_name(*stats.format) : "none")
                  << " checksum=" << reference_.back().checksum
                  << " clock_uncertainty_us=" << stats.uncertainty << " clamped=" << clamped_
                  << " send_p99_us=" << p99(send_elapsed_) << " late_send_batches=" << late_sends_
                  << " ticks=" << reference_.size() << " mismatches=" << mismatches_
                  << " duplicates=" << stats.duplicates
                  << " remote_updates=" << (expected - scores.exact.absent) * (roster_ - 1) << "/"
                  << expected * (roster_ - 1) << stats.usage
                  << " rcvbuf_bytes=" << stats.receive_bytes;
        if (stats.closing) {
            const auto end = stats.closing->midpoint();
            std::cout << " clock_shift_us=" << (end < local_start_ ? "-" : "")
                      << (end < local_start_ ? local_start_ - end : end - local_start_)
                      << " closing_uncertainty_us=" << stats.closing->uncertainty();
        }
        std::cout << '\n';
        auto show = [](const char* label, Score& score) {
            std::cout << label << " missing=" << score.absent << " late=" << score.late
                      << " recipient_p99_us=" << p99(score.recipients)
                      << " whole_p99_us=" << p99(score.whole) << '\n';
        };
        show("exact", scores.exact);
        show("convergence", scores.convergence);
        const auto& required = stats.policy == Policy::strict ? scores.exact : scores.convergence;
        return mismatches_ || required.absent || (opt_.check_clock && !stats.closing) ? 1 : 0;
    }
};
}  // namespace

int run_clients(const ClientOptions& opt, ClientView* view) {
    std::ifstream in(opt.replay);
    Replay replay(in);
    if ((opt.count && !opt.player) || opt.player > replay.players() ||
        (opt.count && opt.count > replay.players() - opt.player + 1))
        throw std::invalid_argument("expected --player FIRST [--count N] within the roster");
    if (view && (opt.player || !view->player || view->player > replay.players()))
        throw std::invalid_argument("live replay view requires the full roster and a valid player");
    if (opt.bots && (view || !opt.trace.empty() || !opt.batch_trace.empty() || opt.check_clock))
        throw std::invalid_argument("bot groups cannot produce benchmark traces or clock reports");
    return ReplayDriver(opt, replay, view).run();
}
}  // namespace experiment
