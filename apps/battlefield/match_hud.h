#pragma once
#include <cstdio>

#include "engine/overlay.h"
#include "siege/match.h"

namespace battlefield {
inline void match_hud(const siege::Round& state, const engine::Camera& camera,
                      const engine::Instance& hero, bool spectator, bool demo, bool paused) {
    using siege::Match;
    const auto size = ImGui::GetIO().DisplaySize;
    auto* ink       = ImGui::GetForegroundDrawList();
    const float x = size.x / 2, bottom = size.y - 15;
    constexpr auto dark = IM_COL32(19, 16, 29, 226), gold = IM_COL32(255, 212, 123, 255),
                   coral = IM_COL32(255, 118, 86, 255), lagoon = IM_COL32(87, 220, 239, 255),
                   paper = IM_COL32(255, 243, 222, 255);
    auto center          = [&](float cx, float cy, float height, ImU32 tint, const char* text) {
        auto* font        = ImGui::GetFont();
        const float width = font->CalcTextSizeA(height, FLT_MAX, 0, text).x;
        ink->AddText(font, height, {cx - width * .5f, cy - height * .5f}, tint, text);
    };
    const unsigned left    = Match::duration - unsigned(state.movement->tick);
    const unsigned seconds = (left + siege::tick_rate - 1) / siege::tick_rate;
    const auto [a, b]      = state.score;
    const auto& p          = state.fighters.front();
    char text[100];
    ink->AddRectFilled({x - 159, 13}, {x + 159, 54}, dark, 5);
    ink->AddRectFilled({x - 155, 13}, {x - 39, 16}, coral);
    ink->AddRectFilled({x + 39, 13}, {x + 155, 16}, lagoon);
    center(x - 117, 35, 14, coral, "CORAL");
    center(x + 117, 35, 14, lagoon, "LAGOON");
    std::snprintf(text, sizeof(text), "%u", a);
    center(x - 61, 34, 24, paper, text);
    std::snprintf(text, sizeof(text), "%u", b);
    center(x + 61, 34, 24, paper, text);
    std::snprintf(text, sizeof(text), "0:%02u", seconds);
    center(x, 34, 20, gold, text);
    if (!left || paused) {
        ink->AddRectFilled({x - 160, size.y * .5f - 39}, {x + 160, size.y * .5f + 39}, dark, 6);
        center(x, size.y * .5f - 11, 24,
               paused  ? paper
               : a > b ? coral
               : b > a ? lagoon
                       : gold,
               paused  ? "PAUSED"
               : a > b ? "CORAL WINS"
               : b > a ? "LAGOON WINS"
                       : "DRAW");
        center(x, size.y * .5f + 17, 15, paper, paused ? "P   Resume" : "R   New round");
        return;
    }
    if (demo) {
        ink->AddRectFilled({16, bottom - 51}, {234, bottom}, dark, 4);
        center(125, bottom - 35, 17, gold, "C I N D E R   G A T E");
        std::snprintf(text, sizeof(text), "Local melee   /   %zu fighters", state.fighters.size());
        center(125, bottom - 15, 14, paper, text);
        return;
    }
    if (!spectator) {
        const auto pos = engine::DebugView{camera}.project(
            hero.position + engine::Vec3{0, p.down ? .64f : 2.22f, 0});
        if (pos) {
            const float px = pos->x, py = pos->y;
            ink->AddRectFilled({px - 20, py - 28}, {px + 20, py - 9}, dark, 4);
            center(px, py - 19, 13, paper, "YOU");
            ink->AddTriangleFilled({px - 10, py - 11}, {px + 10, py - 11}, {px, py + 4}, dark);
            ink->AddTriangleFilled({px - 8, py - 10}, {px + 8, py - 10}, {px, py + 2},
                                   p.hurt ? coral : gold);
        }
    }
    ink->AddRectFilled({x - 218, bottom - 47}, {x + 218, bottom}, dark, 5);
    if (spectator)
        center(x, bottom - 32, 15, gold,
               "SPECTATOR     /     WASD fly     Q E lift     Drag to look");
    else {
        for (unsigned i = 0; i < Match::health(1); ++i) {
            const float px = x - 193 + 17 * i;
            ink->AddRectFilled({px, bottom - 37}, {px + 14, bottom - 28},
                               i >= p.health ? IM_COL32(90, 77, 84, 255)
                               : p.shield    ? gold
                                             : coral,
                               1.5f);
        }
        if (p.down)
            std::snprintf(text, sizeof(text), "Down   %.1f s", double(p.down) / siege::tick_rate);
        else
            std::snprintf(text, sizeof(text), "Captain    /    %u KOs", p.knockdowns);
        center(x - 18, bottom - 33, 14, paper, text);
        center(x + 135, bottom - 33, 14, gold,
               p.down       ? "Recovering"
               : p.shield   ? "Protected"
               : p.cooldown ? "Striking"
                            : "Hold Space to strike");
    }
    center(x, bottom - 13, 13, paper,
           spectator
               ? "F   Take control          P   Pause          H   HUD          R   Restart"
               : "WASD   Move      F   Spectate      P   Pause      H   HUD      R   Restart");
}
}  // namespace battlefield
