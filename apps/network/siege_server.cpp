#include <iostream>
#include <set>

#include "common.h"
#include "recording.h"

namespace {
using namespace experiment;
using namespace siege;
struct Options {
    unsigned players = 4, ticks = 120, drop_every = 0, drop_player = 1;
    std::uint16_t port = 4040;
    IPv4 bind          = engine::udp::loopback;
    Policy policy      = Policy::strict;
    bool check_clock   = false;
    int receive_bytes  = 0;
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
        else if (key == "--drop-every")
            opt.drop_every = number(value, 0);
        else if (key == "--drop-player")
            opt.drop_player = number(value, 1, max_players);
        else if (key == "--trace")
            opt.trace = value;
        else if (key == "--policy" && value == "strict")
            opt.policy = Policy::strict;
        else if (key == "--policy" && value == "eventual")
            opt.policy = Policy::eventual;
        else
            throw std::invalid_argument("invalid server option " + std::string(key));
    }
    if (opt.mode != "integrated" && opt.replay.empty())
        throw std::invalid_argument("simulation and replication require --replay FILE");
    if (!opt.replay.empty() && (shape || opt.trace == opt.replay || opt.policy != Policy::strict))
        throw std::invalid_argument(
            "replay sets players and ticks, requires strict policy and a distinct trace");
    if (opt.mode == "simulation" && network)
        throw std::invalid_argument("simulation does not accept network options");
    return opt;
}

struct Peer {
    Endpoint endpoint{};
    Time nonce{};
};
struct Delivery {
    Tick tick{};
    std::vector<Bytes> packets;
    std::vector<bool> acknowledged;
};
struct Sample {
    Time cutoff, sealed, published, encoded, dispatched, first_input;
    unsigned missing;
    Time receive_start;
    unsigned received;
    Time finished{};
    std::uint64_t repairs{};
    bool different{};
};

// Each (address, port) pair owns at most one player for the entire match.
class Server {
public:
    explicit Server(Options opt)
        : opt_(std::move(opt)), socket_(1, {opt_.bind, opt_.port}), peers_(opt_.players) {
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
        const Usage start;
        // Two final repair opportunities and one last ACK interval. Never wait
        // for receipts to advance the simulation.
        for (Tick t = 1; t <= Tick(opt_.ticks) + retries + 1; ++t) {
            const auto deadline      = cutoff(session_, t);
            const auto receive_start = now();
            unsigned received        = 0;
            while (auto packet = socket_.receive_until(deadline)) {
                ++received;
                if (!handle(*packet, inputs)) ++rejected_;
            }
            std::span<const Movement> batch;
            if (t <= opt_.ticks) {
                batch             = inputs.seal();
                const auto sealed = now();
                state = simulation ? simulation->advance(batch) : recording.frames[t - 1].snapshot;
                const auto published = now();
                auto& frame          = frames_[t % frames_.size()];
                frame.tick           = t;
                frame.packets        = encode(session_, *state);
                frame.acknowledged.assign(opt_.players, false);
                const auto encoded = now();
                send(frame, false);
                samples_.push_back({deadline, sealed, published, encoded, now(),
                                    inputs.first_received().value_or(0), inputs.missing(),
                                    receive_start, received});
                missing_ += inputs.missing();
            }
            const auto before = repairs_;
            for (unsigned age = 1; age <= retries && age < t; ++age) {
                const auto tick = t - age;
                if (tick > opt_.ticks || (opt_.policy == Policy::eventual && tick < opt_.ticks))
                    continue;
                send(frames_[tick % frames_.size()], true);
            }
            if (t <= opt_.ticks) {
                auto& sample    = samples_.back();
                sample.finished = now();
                sample.repairs  = repairs_ - before;
                // A precomputed snapshot cannot reveal a wrong command. Compare
                // all sealed inputs outside dispatch in both replay-driven runs.
                if (!recording.frames.empty() &&
                    !std::ranges::equal(batch, recording.frames[t - 1].commands)) {
                    sample.different = true;
                    ++different_;
                }
            }
        }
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
        return report(*state, usage);
    }

private:
    Options opt_;
    SocketSet socket_;
    std::vector<Peer> peers_;
    Time session_{};
    std::array<Delivery, retries + 1> frames_;
    std::vector<Sample> samples_;
    std::uint64_t missing_{}, rejected_{}, bytes_{}, repairs_{}, dropped_{}, acks_{};
    std::uint64_t late_inputs_{}, different_{};

    void welcome(PlayerId id) {
        const auto& peer = peers_[id - 1];
        socket_.send(0, peer.endpoint, encode(Start{peer.nonce, id, session_, opt_.policy}));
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
        socket_.send(0, packet.from, encode(ClockReply{p, packet.received, now()}));
        return true;
    }
    bool handle(const engine::udp::Datagram& packet, InputBuffer& inputs) {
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
            if (inputs.accept(*i, packet.received)) return true;
            if (packet.received >= cutoff(session_, i->tick)) ++late_inputs_;
            return false;
        }
        const auto* a = std::get_if<Ack>(&*msg);
        if (!a || !owns(a->id) || a->session != session_) return false;
        auto& frame = frames_[a->tick % frames_.size()];
        if (frame.tick != a->tick) return false;
        if (!frame.acknowledged[a->id - 1]) ++acks_;
        frame.acknowledged[a->id - 1] = true;
        return true;
    }
    void send(const Delivery& frame, bool repair) {
        for (unsigned i = 0; i < peers_.size(); ++i) {
            if (repair && frame.acknowledged[i]) continue;
            for (unsigned part = 0; part < frame.packets.size(); ++part) {
                // Reproducible loss of a single fragment on the first path.
                if (!repair && i + 1 == opt_.drop_player && !part && opt_.drop_every &&
                    frame.tick % opt_.drop_every == 0) {
                    ++dropped_;
                    continue;
                }
                const auto& bytes = frame.packets[part];
                socket_.send(0, peers_[i].endpoint, bytes);
                bytes_ += bytes.size();
                if (repair) ++repairs_;
            }
        }
    }
    int report(const Snapshot& state, const Usage& usage) const {
        std::vector<Time> dispatch, ingress;
        for (const auto& s : samples_) {
            dispatch.push_back(s.dispatched - s.cutoff);
            ingress.push_back(s.first_input ? s.published - s.first_input : missing);
        }
        if (!opt_.trace.empty()) {
            auto out = output(opt_.trace);
            out << "tick,cutoff_us,sealed_us,published_us,dispatched_us,first_input_us,missing_"
                   "inputs,encoded_us,finished_us,repair_packets,different_batch,receive_start_us,"
                   "datagrams_read\n";
            Tick tick = 0;
            for (const auto& s : samples_)
                out << ++tick << ',' << s.cutoff << ',' << s.sealed << ',' << s.published << ','
                    << s.dispatched << ',' << s.first_input << ',' << s.missing << ',' << s.encoded
                    << ',' << s.finished << ',' << s.repairs << ',' << s.different << ','
                    << s.receive_start << ',' << s.received << '\n';
            out.close();
        }
        const auto expected = Tick(opt_.players) * opt_.ticks;
        const auto& last    = frames_[opt_.ticks % frames_.size()];
        std::set<IPv4> sources;
        for (const auto& peer : peers_)
            sources.insert(peer.endpoint.address);
        const bool complete =
            opt_.policy == Policy::strict
                ? acks_ == expected
                : std::ranges::all_of(last.acknowledged, [](bool bit) { return bit; });
        std::cout << "server policy=" << name(opt_.policy) << " ticks=" << state.tick
                  << " players=" << opt_.players << " session=" << session_
                  << " checksum=" << state_checksum(state.tick, state.players)
                  << " missing_inputs=" << missing_ << " rejected=" << rejected_
                  << " acked=" << acks_ << "/" << expected << " payload_bytes=" << bytes_
                  << " injected_drops=" << dropped_ << " repair_packets=" << repairs_
                  << " first_input_to_publish_p99_us=" << p99(ingress)
                  << " dispatch_p99_us=" << p99(dispatch) << " mode=" << opt_.mode
                  << " different_batches=" << different_ << " late_inputs=" << late_inputs_
                  << " requested_rcvbuf_bytes=" << opt_.receive_bytes
                  << " rcvbuf_bytes=" << socket_.receive_buffer_bytes()
                  << " source_ips=" << sources.size() << usage << '\n';
        return missing_ || different_ || !complete ? 1 : 0;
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
