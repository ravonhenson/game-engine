#include <charconv>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "pacing.h"
#include "siege/breach.h"

namespace {
using namespace siege;
struct Options {
    unsigned players = 256, ticks = 1200, seed = 37;
    bool paced = false;
    std::string record, replay;
};

bool number(std::string_view text, unsigned& out) {
    auto end    = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, out);
    return result.ec == std::errc{} && result.ptr == end;
}

bool parse(int argc, char** argv, Options& opt) {
    bool generated = false;
    for (int i = 1; i < argc; ++i) {
        std::string_view key = argv[i];
        if (key == "--paced") {
            opt.paced = true;
            continue;
        }
        if (++i == argc || !*argv[i]) return false;
        if (key == "--replay")
            opt.replay = argv[i];
        else if (key == "--record")
            opt.record = argv[i];
        else {
            generated = true;
            unsigned value;
            if (!number(argv[i], value)) return false;
            if (key == "--players")
                opt.players = value;
            else if (key == "--ticks")
                opt.ticks = value;
            else if (key == "--seed")
                opt.seed = value;
            else
                return false;
        }
    }
    return opt.replay.empty() || (!generated && opt.record.empty());
}

int run(Options opt) {
    std::ifstream in;
    std::ofstream out;
    if (!opt.replay.empty()) {
        in.open(opt.replay);
        std::string magic, count, length, seed;
        if (!(in >> magic >> count >> length >> seed) || magic != "BREACH1" ||
            !number(count, opt.players) || !number(length, opt.ticks) || !number(seed, opt.seed))
            throw std::runtime_error("invalid replay header or unreadable file");
    }
    if (!opt.ticks || !opt.players || opt.players > max_players)
        throw std::runtime_error("expected positive ticks and 1..8192 players");
    if (!opt.record.empty()) {
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.open(opt.record);
        out << "BREACH1 " << opt.players << ' ' << opt.ticks << ' ' << opt.seed << '\n';
    }

    World world(opt.players);
    Breach agents(opt.seed);
    std::vector<Movement> decoded(opt.players);
    std::string codes(opt.players, '0');
    std::uint64_t checksum = 0;
    TickPacer<tick_rate> pacer;
    while (world.tick() < opt.ticks) {
        std::span<const Movement> inputs;
        std::uint64_t expected = 0, index = world.tick() + 1;
        if (in.is_open()) {
            std::uint64_t recorded;
            in.width(opt.players + 1);
            if (!(in >> codes >> recorded >> expected) || codes.size() != opt.players ||
                recorded != index)
                throw std::runtime_error("invalid replay at tick " + std::to_string(index));
            for (unsigned i = 0; i < opt.players; ++i) {
                int code = codes[i] - '0';
                if (code < 0 || code > 8) throw std::runtime_error("invalid movement code");
                decoded[i] = {i + 1, code % 3 - 1, code / 3 - 1};
            }
            inputs = decoded;
        } else
            inputs = agents.commands(world);
        if (opt.paced) pacer.wait(index);
        if (!world.step(inputs)) throw std::runtime_error("rejected tick input");
        checksum = world.checksum();
        if (in.is_open() && checksum != expected)
            throw std::runtime_error("checksum mismatch at tick " + std::to_string(index));
        if (out.is_open()) {
            for (auto m : inputs)
                codes[m.id - 1] = char('0' + m.dx + 1 + 3 * (m.dz + 1));
            out << codes << ' ' << index << ' ' << checksum << '\n';
        }
    }
    if (in.is_open() && (!(in >> std::ws).eof() || in.bad()))
        throw std::runtime_error("trailing replay data");
    if (out.is_open()) out.close();
    std::cout << (in.is_open() ? "verified" : "simulated") << " players=" << opt.players
              << " ticks=" << world.tick() << " hz=" << tick_rate << " seed=" << opt.seed
              << " checksum=" << checksum << '\n';
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    Options options;
    if (!parse(argc, argv, options)) {
        std::cerr << "Usage: breach [--paced] [--replay FILE | [--players N] [--ticks N] [--seed "
                     "N] [--record FILE]]\n";
        return 2;
    }
    try {
        return run(options);
    } catch (const std::exception& error) {
        std::cerr << "breach: " << error.what() << '\n';
        return 1;
    }
}
