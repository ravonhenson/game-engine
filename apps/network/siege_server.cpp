#include <iostream>
#include <set>

#include "common.h"
#include "siege/snapshot_history.h"

namespace {
using namespace experiment;
using namespace siege;
struct Options {
    unsigned players = 4, ticks = 120, drop_every = 0, drop_player = 1;
    std::uint16_t port = 4040;
    IPv4 bind          = engine::udp::loopback;
    Policy policy      = Policy::strict;
    std::string trace;
};
Options parse(int argc, char** argv) {
    Options opt;
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 == argc) throw std::invalid_argument("missing argument value");
        const std::string_view key = argv[i], value = argv[i + 1];
        if (key == "--players")
            opt.players = number(value, 1, max_players);
        else if (key == "--ticks")
            opt.ticks = number(value);
        else if (key == "--port")
            opt.port = number(value, 0, 65535);
        else if (key == "--bind")
            opt.bind = lab_address(value);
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
    if (opt.drop_player > opt.players) throw std::invalid_argument("drop target outside roster");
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
    Time cutoff, sealed, published, dispatched, first_input;
    unsigned missing;
};

// Each (address, port) pair owns at most one player for the entire match.
class Server {
public:
    explicit Server(Options opt)
        : opt_(std::move(opt)), socket_(1, {opt_.bind, opt_.port}), peers_(opt_.players) {}

    int run() {
        World world(opt_.players);
        SnapshotHistory history;
        if (!history.capture(world)) throw std::logic_error("missing spawn state");
        std::cout << "listening port=" << socket_.port() << " players=" << opt_.players
                  << std::endl;
        join();
        InputBuffer inputs(session_, opt_.players);
        // Two final repair opportunities and one last ACK interval. Never wait
        // for receipts to advance the simulation.
        for (Tick t = 1; t <= Tick(opt_.ticks) + retries + 1; ++t) {
            const auto deadline = cutoff(session_, t);
            while (auto packet = socket_.receive_until(deadline)) {
                if (!handle(*packet, inputs)) ++rejected_;
            }
            if (t <= opt_.ticks) {
                const auto batch  = inputs.seal();
                const auto sealed = now();
                if (!world.step(batch) || !history.capture(world))
                    throw std::logic_error("invalid simulation tick");
                const auto published = now();
                auto& frame          = frames_[t % frames_.size()];
                frame.tick           = t;
                frame.packets        = encode(session_, *history.latest());
                frame.acknowledged.assign(opt_.players, false);
                send(frame, false);
                samples_.push_back({deadline, sealed, published, now(),
                                    inputs.first_received().value_or(0), inputs.missing()});
                missing_ += inputs.missing();
            }
            for (unsigned age = 1; age <= retries && age < t; ++age) {
                const auto tick = t - age;
                if (tick > opt_.ticks || (opt_.policy == Policy::eventual && tick < opt_.ticks))
                    continue;
                send(frames_[tick % frames_.size()], true);
            }
        }
        return report(world);
    }

private:
    Options opt_;
    SocketSet socket_;
    std::vector<Peer> peers_;
    Time session_{};
    std::array<Delivery, retries + 1> frames_;
    std::vector<Sample> samples_;
    std::uint64_t missing_{}, rejected_{}, bytes_{}, repairs_{}, dropped_{}, acks_{};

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
        if (const auto* p = std::get_if<ClockProbe>(&*msg)) {
            if (!owns(p->id) || p->session != session_ || packet.received >= session_) return false;
            socket_.send(0, packet.from, encode(ClockReply{*p, packet.received, now()}));
            return true;
        }
        if (const auto* i = std::get_if<Input>(&*msg))
            return owns(i->move.id) && i->tick <= opt_.ticks && inputs.accept(*i, packet.received);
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
    int report(const World& world) const {
        std::vector<Time> dispatch, ingress;
        for (const auto& s : samples_) {
            dispatch.push_back(s.dispatched - s.cutoff);
            ingress.push_back(s.first_input ? s.published - s.first_input : missing);
        }
        if (!opt_.trace.empty()) {
            auto out = output(opt_.trace);
            out << "tick,cutoff_us,sealed_us,published_us,dispatched_us,first_input_us,missing_"
                   "inputs\n";
            Tick tick = 0;
            for (const auto& s : samples_)
                out << ++tick << ',' << s.cutoff << ',' << s.sealed << ',' << s.published << ','
                    << s.dispatched << ',' << s.first_input << ',' << s.missing << '\n';
            out.close();
        }
        const auto expected = Tick(opt_.players) * opt_.ticks;
        const auto& last    = frames_[opt_.ticks % frames_.size()];
        const bool complete =
            opt_.policy == Policy::strict
                ? acks_ == expected
                : std::ranges::all_of(last.acknowledged, [](bool bit) { return bit; });
        std::cout << "server policy=" << name(opt_.policy) << " ticks=" << world.tick()
                  << " players=" << opt_.players << " session=" << session_
                  << " checksum=" << world.checksum() << " missing_inputs=" << missing_
                  << " rejected=" << rejected_ << " acked=" << acks_ << "/" << expected
                  << " payload_bytes=" << bytes_ << " injected_drops=" << dropped_
                  << " repair_packets=" << repairs_
                  << " first_input_to_publish_p99_us=" << p99(ingress)
                  << " dispatch_p99_us=" << p99(dispatch) << '\n';
        return missing_ || !complete ? 1 : 0;
    }
};
}  // namespace

int main(int argc, char** argv) try {
    return Server(parse(argc, argv)).run();
} catch (const std::exception& e) {
    std::cerr << "siege_server: " << e.what() << '\n';
    return 1;
}
