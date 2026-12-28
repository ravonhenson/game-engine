#include "siege/match.h"

#include <iostream>
#include <stdexcept>

#include "play_controls.h"

#define CHECK(...)                                                                      \
    do {                                                                                \
        if (!(__VA_ARGS__)) {                                                           \
            std::cerr << "Match failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                                   \
        }                                                                               \
    } while (false)

int main() {
    using namespace siege;
    using engine::Key;
    engine::Input keys;
    battlefield::PlayControls controls;
    keys.set(Key::W, true);
    keys.set(Key::D, true);
    keys.set(Key::Space, true);
    keys.set(Key::Space, false);
    controls.read(keys);
    keys.begin_frame();
    controls.read(keys);
    auto input = controls.command(keys);
    CHECK(input && input->dx == -1 && input->dz == 1 && input->attack);
    CHECK(!controls.command(keys)->attack);
    keys.set(Key::F, true);
    controls.read(keys);
    CHECK(!controls.command(keys));
    keys.lose_focus();
    keys.begin_frame();
    keys.set(Key::F, true);
    controls.read(keys);
    input = controls.command(keys);
    CHECK(input && !input->dx && !input->dz && !input->attack);
    for (auto layout :
         {std::vector<Player>{{2, 1000, 1500}}, std::vector<Player>{{1, 0, 1000}, {2, 0, 1000}},
          std::vector<Player>{{1, 5000, 0}}}) {
        try {
            World bad(layout);
            CHECK(false);
        } catch (const std::invalid_argument&) {
        }
    }
    for (PlayerId count : {0u, 1u, 15u, Match::limit + 2}) {
        try {
            Match bad(count);
            CHECK(false);
        } catch (const std::invalid_argument&) {
        }
    }

    Match duel(2);
    const auto first = duel.snapshot();
    CHECK(*first->movement == spawn_state(2));
    CHECK(!duel.step(Order{2, 0, true}) && first == duel.snapshot());
    for (int i = 0; i < 35; ++i)
        CHECK(duel.step());
    CHECK(duel.snapshot()->fighters[0].health == 6);
    CHECK(duel.step());
    const auto hit = duel.snapshot();
    CHECK(hit->movement->tick == 36);
    CHECK(hit->fighters[0].target == 2 && hit->fighters[1].target == 1);
    CHECK(hit->fighters[0].health == 4 && hit->fighters[1].health == 4);
    for (unsigned i = 1; i < Match::swing; ++i)
        CHECK(duel.step());
    CHECK(duel.snapshot()->fighters[0].health == 4);
    for (unsigned i = 0; i <= Match::swing; ++i)
        CHECK(duel.step());
    const auto down = duel.snapshot();
    CHECK(down->score[0] == 1 && down->score[1] == 1);
    CHECK(down->fighters[0].down == Match::recovery && !down->fighters[1].health);
    for (unsigned i = 1; i < Match::recovery; ++i)
        CHECK(duel.step(Order{1, 0, true}));
    CHECK(down->movement->players == duel.snapshot()->movement->players);
    CHECK(duel.step());
    CHECK(duel.snapshot()->fighters[0].shield == Match::shield);
    for (unsigned i = 1; i < Match::shield; ++i)
        CHECK(duel.step());
    CHECK(duel.snapshot()->fighters[0].health == 6);
    CHECK(first->movement->tick == 0 && hit->fighters[0].health == 4);

    Match manual(2);
    CHECK(manual.step(Order{1, 0, false}));
    CHECK(manual.snapshot()->movement->players[0].x == first->movement->players[0].x + 50);
    for (unsigned i = 0; i < 140; ++i)
        CHECK(manual.step(Order{0, 1, false}));
    CHECK(manual.snapshot()->score[0] == 0 && manual.snapshot()->score[1] == 1);

    Match a(256), b(256);
    for (unsigned i = 0; i < Match::duration; ++i) {
        CHECK(a.step() && b.step());
        if (i % tick_rate == 0) {
            CHECK(*a.snapshot()->movement == *b.snapshot()->movement);
            CHECK(a.snapshot()->fighters == b.snapshot()->fighters);
        }
    }
    const auto final = a.snapshot();
    CHECK(final->movement->tick == Match::duration && final->score == b.snapshot()->score);
    CHECK(!a.step() && a.snapshot() == final);
    std::array<unsigned, 2> total{};
    for (unsigned i = 0; i < final->fighters.size(); ++i)
        total[i % 2] += final->fighters[i].knockdowns;
    CHECK(final->score == total && total[0] && total[1]);
    std::cout << "30s score " << total[0] << " - " << total[1] << '\n';
}
