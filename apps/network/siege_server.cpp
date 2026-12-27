#include <array>
#include <iostream>
#include <limits>
#include <numeric>
#include <optional>
#include <set>

#include "common.h"
#include "recording.h"
#include "siege/replication.h"
#include "trace_paths.h"

namespace {
using namespace experiment;
using namespace siege;
struct Options {
    unsigned players = 4, ticks = 120, drop_every = 0, drop_player = 1;
    unsigned send_batch   = 1;
    unsigned drain_limit  = 0;
    // Snapshots resent per simulated tick. Zero removes the limit.
    std::optional<unsigned> repair_limit;
    std::uint16_t port    = 4040;
    IPv4 bind             = engine::udp::loopback;
    Policy policy         = Policy::strict;
    SnapshotFormat format = SnapshotFormat::full32;
    bool check_clock      = false;
    int receive_bytes     = 0;
    std::string trace, replay, mode = "integrated";
};
Options parse(int argc, char** argv) {
    Options opt;
    bool shape = false, network = false;
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 == argc) throw std::invalid_argument("missing argument value");
        const std::string_view key = argv[i], value = argv[i + 1];
        if (key == "--players" || key == "--ticks") shape = true;
        if (key != "--mode" && key != "--replay" && key != "--trace") network = true;
        if (key == "--mode" &&
            (value == "simulation" || value == "replication" || value == "integrated"))
            opt.mode = value;
        else if (key == "--replay")
            opt.replay = value;
        else if (key == "--players")
            opt.players = number(value, 1, max_players);
        else if (key == "--ticks")
            opt.ticks = number(value);
        else if (key == "--port")
            opt.port = number(value, 0, 65535);
        else if (key == "--bind")
            opt.bind = lab_address(value);
        else if (key == "--check-clock")
            opt.check_clock = number(value, 0, 1);
        else if (key == "--receive-bytes")
            opt.receive_bytes = number(value, 1, std::numeric_limits<int>::max());
        else if (key == "--send-batch")
            opt.send_batch = number(value, 1, engine::udp::max_send_batch);
        else if (key == "--drain-limit")
            opt.drain_limit = number(value, 0, 256);
        else if (key == "--repair-limit")
            opt.repair_limit = number(value, 0, retries * max_players);
        else if (key == "--drop-every")
            opt.drop_every = number(value, 0);
        else if (key == "--drop-player")
            opt.drop_player = number(value, 1, max_players);
        else if (key == "--trace")
            opt.trace = value;
        else if (key == "--snapshot-format") {
            if (value == "full32")
                opt.format = SnapshotFormat::full32;
            else if (value == "grid16")
                opt.format = SnapshotFormat::grid16;
            else if (value == "grid16-fixed")
                opt.format = SnapshotFormat::grid16_fixed;
            else
                throw std::invalid_argument("expected full32, grid16-fixed or grid16");
        } else if (key == "--policy" && value == "strict")
            opt.policy = Policy::strict;
        else if (key == "--policy" && value == "eventual")
            opt.policy = Policy::eventual;
        else
            throw std::invalid_argument("invalid server option " + std::string(key));
    }
    if (opt.mode != "integrated" && opt.replay.empty())
        throw std::invalid_argument("simulation and replication require --replay FILE");
    if (!opt.replay.empty() && (shape || opt.policy != Policy::strict))
        throw std::invalid_argument("replay sets players and ticks and requires strict policy");
    check_trace_paths({opt.replay, opt.trace});
    if (opt.mode == "simulation" && network)
        throw std::invalid_argument("simulation does not accept network options");
    if (opt.send_batch > 1 && !SocketSet::supports_send_batch())
        throw std::invalid_argument("--send-batch above 1 requires Linux sendmmsg");
    return opt;
}

struct Peer {
    Endpoint endpoint{};
    Time nonce{};
};
struct SendStats {
    std::uint64_t calls{}, partial{}, packets{}, bytes{};
};
// Whole snapshots only. A partial one cannot be verified by its recipient.
struct RepairBudget {
    std::size_t left = std::numeric_limits<std::size_t>::max();
    std::uint64_t deferred{};
    std::optional<unsigned> next;
};
struct Destination {
    PlayerId player;
    unsigned fragment;
};
struct DrainStats {
    unsigned gaps{}, packets{}, inputs{}, full{};
    Time elapsed{};
};
struct Sample {
    Time cutoff, sealed, published, encoded, dispatched, first_input;
    unsigned missing;
    Time receive_start;
    unsigned received;
    Time finished{};
    std::uint64_t repairs{}, deferred{};
    bool different{};
    DrainStats drain{};
    Time initial_drain{};
};

// Each (address, port) pair owns at most one player for the entire match.
class Server {
public:
    explicit Server(Options opt)
        : opt_(std::move(opt)), socket_(1, {opt_.bind, opt_.port}), peers_(opt_.players) {
        everyone_.resize(opt_.players);
        std::iota(everyone_.begin(), everyone_.end(), 0u);
        // Leave small matches alone. Large ones resend to 1/16 of the roster per tick.
        repair_limit_ = opt_.repair_limit.value_or(std::max(32u, opt_.players / 16));
        if (opt_.receive_bytes) socket_.request_receive_buffer(opt_.receive_bytes);
    }

    int run(const Recording& recording) {
        std::optional<Simulation> simulation;
        if (opt_.mode == "integrated") simulation.emplace(opt_.players);
        samples_.reserve(recording.frames.size());
        PublishedSnapshot state;
        std::cout << "listening port=" << socket_.port() << " players=" << opt_.players
                  << std::endl;
        join();
        InputBuffer inputs(session_, opt_.players);
        DeliveryWindow deliveries(session_, opt_.players, opt_.ticks, opt_.policy, opt_.format);
        const Usage start;
        // Two final repair opportunities and one last ACK interval. Never wait
        // for receipts to advance the simulation.
        for (Tick t = 1; t <= Tick(opt_.ticks) + retries + 1; ++t) {
            dispatch_tick_           = t;
            const auto deadline      = cutoff(session_, t);
            const auto receive_start = now();
            unsigned received        = 0;
            while (auto packet = socket_.receive_until(deadline)) {
                ++received;
                if (!handle(*packet, inputs, deliveries)) ++rejected_;
            }
            Sample sample{};
            auto between = [&] { drain(inputs, deliveries, sample.drain); };
            std::span<const Movement> batch;
            if (t <= opt_.ticks) {
                batch             = inputs.seal();
                const auto sealed = now();
                state = simulation ? simulation->advance(batch) : recording.frames[t - 1].snapshot;
                const auto published = now();
                const auto& frame    = deliveries.publish(*state);
                const auto encoded   = now();
                sample               = {deadline,
                                        sealed,
                                        published,
                                        encoded,
                                        0,
                                        inputs.first_received().value_or(0),
                                        inputs.missing(),
                                        receive_start,
                                        received};
                send(frame, everyone_, nullptr, between);
                sample.dispatched    = now();
                sample.initial_drain = sample.drain.elapsed;
                missing_ += inputs.missing();
            }
            const auto before = repairs_.packets;
            // The final drain delays no later tick and already ends after two passes.
            RepairBudget budget;
            if (repair_limit_ && t <= opt_.ticks) budget.left = repair_limit_;
            for (const auto& [frame, players] : deliveries.repairs(t, repair_start_))
                send(*frame, players, &budget, between);
            if (budget.next) repair_start_ = *budget.next;
            deferred_ += budget.deferred;
            if (t <= opt_.ticks) {
                sample.finished = now();
                sample.repairs  = repairs_.packets - before;
                sample.deferred = budget.deferred;
                // A precomputed snapshot cannot reveal a wrong command. Compare
                // all sealed inputs outside dispatch in both replay-driven runs.
                if (!recording.frames.empty() &&
                    !std::ranges::equal(batch, recording.frames[t - 1].commands)) {
                    sample.different = true;
                    ++different_;
                }
                samples_.push_back(sample);
            }
        }
        dispatch_tick_   = 0;
        const auto usage = Usage().since(start);
        // Freeze the match before the closing clock exchange. Late commands
        // and ACKs cannot change the outcome during the diagnostic interval.
        if (opt_.check_clock) {
            const auto stop = now() + 250'000;
            while (auto packet = socket_.receive_until(stop)) {
                const auto msg = decode(packet->bytes);
                if (msg && std::holds_alternative<ClockProbe>(*msg))
                    reply_clock(std::get<ClockProbe>(*msg), *packet);
            }
        }
        return report(*state, usage, deliveries);
    }

private:
    Options opt_;
    SocketSet socket_;
    std::vector<Peer> peers_;
    Time session_{};
    Tick dispatch_tick_{};
    std::vector<Sample> samples_;
    std::uint64_t missing_{}, rejected_{}, dropped_{};
    SendStats initial_, repairs_;
    std::vector<unsigned> everyone_;
    unsigned repair_limit_{}, repair_start_{};
    std::uint64_t deferred_{};
    std::array<engine::udp::Outbound, engine::udp::max_send_batch> pending_;
    std::array<Destination, engine::udp::max_send_batch> destinations_;
    std::uint64_t late_inputs_{}, different_{};

    // Keep the same spacing as the 32-datagram Linux experiment on sendto.
    unsigned drain_interval() const { return opt_.send_batch == 1 ? 32 : opt_.send_batch; }

    void report_sends() const {
        std::cout << " snapshot_format=" << format_name(opt_.format)
                  << " send_batch=" << opt_.send_batch
                  << " send_api=" << (opt_.send_batch == 1 ? "sendto" : "sendmmsg")
                  << " drain_limit=" << opt_.drain_limit << " drain_interval=" << drain_interval()
                  << " initial_calls=" << initial_.calls << " initial_partial=" << initial_.partial
                  << " repair_calls=" << repairs_.calls << " repair_partial=" << repairs_.partial
                  << " initial_packets=" << initial_.packets << " initial_bytes=" << initial_.bytes
                  << " payload_bytes=" << initial_.bytes + repairs_.bytes
                  << " injected_drops=" << dropped_ << " repair_packets=" << repairs_.packets
                  << " repair_limit=" << repair_limit_ << " repair_deferred=" << deferred_;
    }
    void transmit(PlayerId id, std::span<const std::uint8_t> bytes, std::string_view phase,
                  Tick tick = 0, unsigned fragment = 0) {
        const auto result = socket_.try_send(0, peers_[id - 1].endpoint, bytes);
        if (!result) fail_send(result, "UDP sendto", phase, tick, {id, fragment});
    }

    [[noreturn]] void fail_send(engine::udp::SendResult result, const char* operation,
                                std::string_view phase, Tick tick, Destination target) const {
        // Stop on the first failed datagram. An interrupted fanout or repair
        // never contributes a row to the completed dispatch samples.
        std::cout << "server_failure phase=" << phase << " session=" << session_
                  << " dispatch_tick=" << dispatch_tick_ << " failed_tick=" << tick
                  << " last_complete_tick=" << samples_.size() << " player=" << target.player
                  << " fragment=" << target.fragment << " errno=" << result.error.value()
                  << " temporary=" << result.temporary();
        report_sends();
        std::cout << " sndbuf_bytes=" << socket_.send_buffer_bytes()
                  << " rcvbuf_bytes=" << socket_.receive_buffer_bytes() << std::endl;
        write_trace();
        throw std::system_error(result.error, operation);
    }
    void welcome(PlayerId id) {
        const auto& peer = peers_[id - 1];
        transmit(id, encode(Start{peer.nonce, id, session_, opt_.policy}), "start");
    }
    void join() {
        std::set<Endpoint> endpoints;
        const auto stop = now() + timeout;
        while (endpoints.size() < peers_.size()) {
            auto packet = socket_.receive_until(stop);
            if (!packet) throw std::runtime_error("timed out waiting for roster");
            if (!private_address(packet->from.address) ||
                (opt_.bind == engine::udp::loopback && packet->from.address != opt_.bind))
                continue;
            const auto msg = decode(packet->bytes);
            const auto* j  = msg ? std::get_if<Join>(&*msg) : nullptr;
            if (!j || j->players != opt_.players || j->ticks != opt_.ticks ||
                peers_[j->id - 1].endpoint.port || !endpoints.insert(packet->from).second)
                continue;
            peers_[j->id - 1] = {packet->from, j->nonce};
        }
        session_ = now() + 250'000;
        for (unsigned id = 1; id <= opt_.players; ++id)
            welcome(id);
    }
    bool reply_clock(const ClockProbe& p, const engine::udp::Datagram& packet) {
        if (p.session != session_ || !p.id || p.id > peers_.size() ||
            peers_[p.id - 1].endpoint != packet.from)
            return false;
        transmit(p.id, encode(ClockReply{p, packet.received, now()}), "clock");
        return true;
    }
    bool handle(const engine::udp::Datagram& packet, InputBuffer& inputs,
                DeliveryWindow& deliveries, DrainStats* stats = nullptr) {
        const auto msg = decode(packet.bytes);
        if (!msg) return false;
        auto owns = [&](PlayerId id) {
            return id && id <= peers_.size() && peers_[id - 1].endpoint == packet.from;
        };
        if (const auto* j = std::get_if<Join>(&*msg)) {
            if (!owns(j->id) || peers_[j->id - 1].nonce != j->nonce || j->players != opt_.players ||
                j->ticks != opt_.ticks)
                return false;
            welcome(j->id);
            return true;
        }
        if (const auto* p = std::get_if<ClockProbe>(&*msg))
            return packet.received < session_ && reply_clock(*p, packet);
        if (const auto* i = std::get_if<Input>(&*msg)) {
            if (!owns(i->move.id) || i->session != session_ || !i->tick || i->tick > opt_.ticks)
                return false;
            if (inputs.accept(*i, packet.received)) {
                if (stats) ++stats->inputs;
                return true;
            }
            if (packet.received >= cutoff(session_, i->tick)) ++late_inputs_;
            return false;
        }
        const auto* a = std::get_if<Ack>(&*msg);
        return a && owns(a->id) && deliveries.acknowledge(*a, packet.received);
    }
    void drain(InputBuffer& inputs, DeliveryWindow& deliveries, DrainStats& stats) {
        // The sealed batch has its own storage. Reads can fill future slots
        // and mark ACKs, but never change the snapshot already on the wire.
        const auto start = now();
        ++stats.gaps;
        unsigned read = 0;
        while (read < opt_.drain_limit) {
            const auto packet = socket_.try_receive();
            if (!packet) break;
            ++read;
            if (!handle(*packet, inputs, deliveries, &stats)) ++rejected_;
        }
        stats.packets += read;
        if (read == opt_.drain_limit) ++stats.full;
        stats.elapsed += now() - start;
    }
    void send(const Delivery& frame, std::span<const unsigned> players, RepairBudget* budget,
              auto&& between) {
        const bool repair   = budget;
        auto& stats         = repair ? repairs_ : initial_;
        const auto phase    = repair ? "repair" : "initial";
        unsigned count      = 0;
        unsigned since_read = 0;
        // Flush each frame separately. A short send accepts exactly the prefix
        // reported by Linux, even when loss injection or ACKs left holes.
        auto flush = [&] {
            auto remaining = std::span(pending_).first(count);
            while (!remaining.empty()) {
                const auto [sent, status] = socket_.try_send_batch(0, remaining);
                if (!status)
                    fail_send(status, "UDP sendmmsg", phase, frame.tick,
                              destinations_[count - remaining.size()]);
                ++stats.calls;
                if (sent < remaining.size()) ++stats.partial;
                stats.packets += sent;
                for (const auto& packet : remaining.first(sent))
                    stats.bytes += packet.bytes.size();
                remaining = remaining.subspan(sent);
            }
            count = 0;
        };
        for (const auto i : players) {
            // An ACK can arrive between groups, after this pass was planned.
            if (repair && frame.acknowledged[i]) continue;
            if (repair && !budget->left) {
                if (!budget->next) budget->next = i;
                ++budget->deferred;
                continue;
            }
            if (repair) --budget->left;
            for (unsigned part = 0; part < frame.packets.size(); ++part) {
                // Reproducible loss of a single fragment on the first path.
                if (!repair && i + 1 == opt_.drop_player && !part && opt_.drop_every &&
                    frame.tick % opt_.drop_every == 0) {
                    ++dropped_;
                    continue;
                }
                // Only read when another datagram is due. Never split a
                // partial submission or extend dispatch after its last send.
                if (opt_.drain_limit) {
                    if (since_read == drain_interval()) {
                        between();
                        since_read = 0;
                    }
                    ++since_read;
                }
                const auto& bytes = frame.packets[part];
                if (opt_.send_batch == 1) {
                    transmit(i + 1, bytes, phase, frame.tick, part);
                    ++stats.calls;
                    ++stats.packets;
                    stats.bytes += bytes.size();
                } else {
                    pending_[count]      = {peers_[i].endpoint, bytes};
                    destinations_[count] = {i + 1, part};
                    if (++count == opt_.send_batch) flush();
                }
            }
        }
        if (count) flush();
    }
    void write_trace() const {
        if (opt_.trace.empty()) return;
        auto out = output(opt_.trace);
        out << "tick,cutoff_us,sealed_us,published_us,dispatched_us,first_input_us,missing_"
               "inputs,encoded_us,finished_us,repair_packets,different_batch,receive_start_us,"
               "datagrams_read,drain_gaps,drain_packets,drain_inputs,drain_full,initial_drain_us,"
               "repair_drain_us,repair_deferred\n";
        Tick tick = 0;
        for (const auto& s : samples_)
            out << ++tick << ',' << s.cutoff << ',' << s.sealed << ',' << s.published << ','
                << s.dispatched << ',' << s.first_input << ',' << s.missing << ',' << s.encoded
                << ',' << s.finished << ',' << s.repairs << ',' << s.different << ','
                << s.receive_start << ',' << s.received << ',' << s.drain.gaps << ','
                << s.drain.packets << ',' << s.drain.inputs << ',' << s.drain.full << ','
                << s.initial_drain << ',' << s.drain.elapsed - s.initial_drain << ','
                << s.deferred << '\n';
        out.close();
    }
    int report(const Snapshot& state, const Usage& usage, const DeliveryWindow& deliveries) const {
        std::vector<Time> dispatch, ingress;
        std::uint64_t drain_packets{}, drain_inputs{};
        for (const auto& s : samples_) {
            drain_packets += s.drain.packets;
            drain_inputs += s.drain.inputs;
            dispatch.push_back(s.dispatched - s.cutoff);
            ingress.push_back(s.first_input ? s.published - s.first_input : missing);
        }
        write_trace();
        const auto expected = Tick(opt_.players) * opt_.ticks;
        std::set<IPv4> sources;
        for (const auto& peer : peers_)
            sources.insert(peer.endpoint.address);
        std::cout << "server policy=" << name(opt_.policy) << " ticks=" << state.tick
                  << " players=" << opt_.players << " session=" << session_
                  << " checksum=" << state_checksum(state.tick, state.players)
                  << " missing_inputs=" << missing_ << " rejected=" << rejected_
                  << " acked=" << deliveries.acknowledged() << "/" << expected;
        report_sends();
        std::cout << " first_input_to_publish_p99_us=" << p99(ingress)
                  << " drain_packets=" << drain_packets << " drain_inputs=" << drain_inputs
                  << " dispatch_p99_us=" << p99(dispatch) << " mode=" << opt_.mode
                  << " replay_checked=" << !opt_.replay.empty()
                  << " different_batches=" << different_ << " late_inputs=" << late_inputs_
                  << " requested_rcvbuf_bytes=" << opt_.receive_bytes
                  << " rcvbuf_bytes=" << socket_.receive_buffer_bytes()
                  << " sndbuf_bytes=" << socket_.send_buffer_bytes()
                  << " source_ips=" << sources.size() << usage << '\n';
        return missing_ || different_ || !deliveries.complete() ? 1 : 0;
    }
};
}  // namespace

int main(int argc, char** argv) try {
    auto opt = parse(argc, argv);
    Recording recording;
    if (!opt.replay.empty()) {
        recording.load(opt.replay, opt.mode == "replication");
        if (opt.mode == "simulation") return simulate(recording, opt.trace);
        opt.players = recording.players;
        opt.ticks   = recording.frames.size();
    }
    if (opt.drop_player > opt.players) throw std::invalid_argument("drop target outside roster");
    return Server(std::move(opt)).run(recording);
} catch (const std::exception& e) {
    std::cerr << "siege_server: " << e.what() << '\n';
    return 1;
}
