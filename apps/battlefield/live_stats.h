#pragma once
#include "dispatch.h"
#include "engine/profile.h"
#ifdef ENGINE_TOOLS
#include <cstdio>

#include "engine/overlay.h"
#endif

namespace battlefield {
// The local launcher starts the writer before the viewer. Read only complete
// windows for this exact loopback session and retry a partial row next poll.
class LiveStats {
public:
    explicit LiveStats(const std::string& path) {
        if (path.empty()) return;
        file_.open(path);
        if (!file_) throw std::runtime_error("cannot open server metrics");
    }

    void update(experiment::Time now, experiment::Time session, unsigned players) {
        if (!file_.is_open() || now < next_) return;
        next_ = now + 100'000;
        file_.clear();
        for (;;) {
            const auto pos = file_.tellg();
            std::string line;
            if (!std::getline(file_, line) || file_.eof()) {
                file_.clear();
                file_.seekg(pos);
                break;
            }
            auto row = experiment::Dispatch::parse(line);
            if (row && row->session == session && row->players == players) latest = row;
        }
    }
    std::optional<experiment::Dispatch> latest;

#ifdef ENGINE_TOOLS
    void draw(unsigned players, const engine::profile::Frame& frame) const {
        auto* ink           = ImGui::GetForegroundDrawList();
        const float right   = ImGui::GetIO().DisplaySize.x - 16;
        const float x       = right - 226;
        constexpr auto mint = IM_COL32(111, 240, 206, 255), gold = IM_COL32(255, 204, 107, 255),
                       paper = IM_COL32(233, 243, 255, 255), muted = IM_COL32(157, 188, 218, 255);
        ink->AddRectFilled({x, 16}, {right, file_.is_open() ? 195.f : 84.f},
                           IM_COL32(12, 21, 38, 232), 5);
        ink->AddRectFilled({x, 16}, {x + 3, file_.is_open() ? 195.f : 84.f}, mint);
        char text[96];
        auto line = [&](float y, ImU32 tint, const char* label) {
            ink->AddText({x + 14, y}, tint, label);
        };
        std::snprintf(text, sizeof(text), "ROSTER    %u players", players);
        line(25, mint, text);
        if (frame.previous_instances)
            std::snprintf(text, sizeof(text), "Visible    %u", frame.previous_instances->visible);
        else
            std::snprintf(text, sizeof(text), "Visible    --");
        line(51, paper, text);
        if (frame.previous_gpu_ms)
            std::snprintf(text, sizeof(text), "GPU    %.2f ms", *frame.previous_gpu_ms);
        else
            std::snprintf(text, sizeof(text), "GPU    --");
        ink->AddText({x + 115, 51}, paper, text);
        if (!file_.is_open()) return;
        ink->AddLine({x + 14, 78}, {right - 14, 78}, IM_COL32(75, 98, 121, 255));
        if (!latest) {
            line(93, muted, "Collecting 60 server ticks");
            return;
        }
        const auto& d = *latest;
        std::snprintf(text, sizeof(text), "DISPATCH    %llu - %llu",
                      static_cast<unsigned long long>(d.last - d.window + 1),
                      static_cast<unsigned long long>(d.last));
        line(87, mint, text);
        std::snprintf(text, sizeof(text), "p50   %.2f     p99   %.2f ms", d.p50 * .001,
                      d.p99 * .001);
        line(109, d.p99 >= experiment::budget ? gold : paper, text);
        const float ratio = std::min(1., double(d.p99) / experiment::budget);
        ink->AddRectFilled({x + 14, 131}, {right - 14, 135}, IM_COL32(65, 88, 110, 255));
        ink->AddRectFilled({x + 14, 131}, {x + 14 + 198 * ratio, 135}, ratio >= 1 ? gold : mint);
        std::snprintf(text, sizeof(text), "Past next tick    %u / %u", d.late, d.window);
        line(142, d.late ? gold : muted, text);
        std::snprintf(text, sizeof(text), "Payload    %.2f Mbit/s", 8. * d.bytes / d.elapsed);
        line(165, paper, text);
    }
#endif
private:
    std::ifstream file_;
    experiment::Time next_{};
};
}  // namespace battlefield
