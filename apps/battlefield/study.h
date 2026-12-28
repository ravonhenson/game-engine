#pragma once
#include <array>
#include <cstdio>
#include <fstream>

#include "engine/overlay.h"

namespace battlefield {
// A separate, labelled chapter in the film. The launcher reduces the two
// archived series and checks every p99 against the original per-tick samples.
class Study {
    struct Row {
        unsigned players, worst_us, passes, missing_acks;
    };
    std::array<Row, 5> rows_{};

public:
    explicit Study(const std::string& file) {
        std::ifstream data(file);
        for (auto& r : rows_)
            if (!(data >> r.players >> r.worst_us >> r.passes >> r.missing_acks) || !r.players ||
                r.passes > 3)
                throw std::invalid_argument("incomplete EC2 study");
    }

    void draw(float seconds, unsigned fighters) const {
        constexpr auto paper = IM_COL32(255, 244, 230, 255), dim = IM_COL32(200, 193, 205, 255),
                       coral = IM_COL32(255, 124, 92, 255), teal = IM_COL32(75, 220, 201, 255),
                       amber = IM_COL32(255, 203, 114, 255), dark = IM_COL32(18, 15, 28, 245);
        auto* ink       = ImGui::GetForegroundDrawList();
        const auto size = ImGui::GetIO().DisplaySize;
        const float x = 34, y = (size.y - 354) / 2;
        auto text = [&](float dx, float dy, float height, ImU32 color, const char* label) {
            ink->AddText(ImGui::GetFont(), height, {x + dx, y + dy}, color, label);
        };
        ink->AddRectFilled({x - 18, y - 16}, {x + 331, y + 340}, dark, 8);
        text(0, 0, 14, amber, "ARCHIVED    /    EC2 UDP TRIALS");
        text(0, 23, 24, paper, "Where delivery breaks down");
        text(0, 57, 14, dim, "Full roster at 60 Hz    /    Three 10 s trials per size");
        text(0, 91, 14, dim, "Clients");
        text(65, 91, 14, dim, "Worst dispatch p99");
        text(267, 91, 14, dim, "Passes");
        char label[110];
        for (unsigned i = 0; i < rows_.size(); ++i) {
            const auto& r        = rows_[i];
            const auto tint      = r.passes == 3 ? teal : r.passes ? amber : coral;
            const float line     = 117.f + 28 * i;
            const float fraction = std::clamp(seconds - .8f * i, 0.f, 1.f);
            std::snprintf(label, sizeof(label), "%u", r.players);
            text(0, line, 16, paper, label);
            ink->AddRectFilled({x + 65, y + line + 4}, {x + 176, y + line + 13},
                               IM_COL32(76, 68, 86, 255), 2);
            ink->AddRectFilled(
                {x + 65, y + line + 4},
                {x + 65 + 111 * std::min(1.f, r.worst_us / 25000.f) * fraction, y + line + 13},
                tint, 2);
            if (fraction >= 1) {
                std::snprintf(label, sizeof(label), "%.3f ms", r.worst_us * .001);
                text(187, line, 16, paper, label);
                std::snprintf(label, sizeof(label), "%u / 3", r.passes);
                text(274, line, 16, tint, label);
            }
        }
        ink->AddLine({x, y + 262}, {x + 311, y + 262}, IM_COL32(85, 76, 94, 255));
        text(0, 274, 15, paper, "Dispatch target    < 25 ms at p99");
        if (seconds > 4.3f) {
            const auto& edge = rows_[seconds < 7.5f ? 2 : seconds < 11.f ? 3 : 4];
            if (seconds >= 7.5f && seconds < 11.f)
                std::snprintf(label, sizeof(label), "%u clients    /    %u missing ACKs",
                              edge.players, edge.missing_acks);
            else
                std::snprintf(label, sizeof(label), "%u clients    /    %u of 3 strict passes",
                              edge.players, edge.passes);
            text(0, 299, 17, amber, label);
        }
        std::snprintf(label, sizeof(label), "Local melee   /   %u fighters", fighters);
        ink->AddRectFilled({size.x - 218, size.y - 48}, {size.x - 16, size.y - 16}, dark, 4);
        ink->AddText({size.x - 205, size.y - 40}, paper, label);
    }
};
}  // namespace battlefield
