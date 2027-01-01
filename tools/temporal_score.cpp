// Compare --stability-study frames to --stability-reference without a GPU.
// Reporting a change in signed error removes actual motion from the score.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "platform/image.h"

namespace {
namespace fs = std::filesystem;
using Image  = platform::Pixels;
struct Segment {
    const char* name;
    int first, last;
    bool moving = false;
};
constexpr Segment segments[] = {{"still", 0, 15},
                                {"turn", 16, 27, true},
                                {"travel", 28, 39, true},
                                {"settle", 40, 63},
                                {"held", 64, 71}};

Image read(const fs::path& folder, const std::string& track, int index) {
    const auto file = (folder / (track + "-" + std::to_string(index) + ".png")).string();
    Image image;
    if (!platform::load_image(file.c_str(), image, true) || image.width < 8 || image.height < 8)
        throw std::runtime_error("Missing or invalid frame " + file);
    return image;
}

// Work in quarter display levels so threshold comparisons are exact.
int brightness(const Image& frame, size_t i) {
    const auto* rgb = frame.rgba.data() + 4 * i;
    return rgb[0] + 2 * rgb[1] + rgb[2];
}
bool changed(const Image& a, const Image& b) {
    for (size_t i = 0; i < a.rgba.size(); i += 4)
        for (int j = 0; j < 3; ++j)
            if (a.rgba[i + j] != b.rgba[i + j]) return true;
    return false;
}
double gradient(const Image& image, size_t i) {
    int y  = brightness(image, i);
    int dx = brightness(image, i + 1) - y, dy = brightness(image, i + image.width) - y;
    return dx * dx + dy * dy;
}

// A pixel may retain the previous color even when its change from one
// frame to the next is small. Follow sharp steps in the reference for
// two more frames, including the transition from moving to stopped.
// Edges, fine detail and shading changes can all trigger this diagnostic.
struct EdgeCounts {
    uint64_t eligible{}, over24{}, over48{}, moving{}, flat{};
    int peak{}, x{}, y{}, frame{};
};
struct EdgeBatch {
    struct Step {
        size_t pixel;
        int target, direction, minimum;
    };
    std::vector<Step> steps;
    size_t segment{};
    int start{};

    void follow(const Image& image, const Image& reference, bool moving, EdgeCounts* counts) {
        for (auto& step : steps) {
            const size_t i = step.pixel;
            const int y    = brightness(reference, i);
            if (std::abs(y - step.target) > 4 * 6) step.direction = 0;
            if (!step.direction) continue;
            step.minimum = std::min(step.minimum, step.direction * (brightness(image, i) - y));
            if (!counts) continue;
            ++counts->eligible;
            if (step.minimum > counts->peak) {
                counts->peak  = step.minimum;
                counts->x     = int(i % reference.width);
                counts->y     = int(i / reference.width);
                counts->frame = start;
            }
            if (step.minimum <= 4 * 24) continue;
            ++counts->over24;
            counts->over48 += step.minimum > 4 * 48;
            counts->moving += moving;
            int lo = y, hi = y;
            for (size_t row = 0; row < 3; ++row) {
                const size_t first = i - reference.width - 1 + row * reference.width;
                for (size_t j = first; j < first + 3; ++j) {
                    const int sample = brightness(reference, j);
                    lo               = std::min(lo, sample);
                    hi               = std::max(hi, sample);
                }
            }
            counts->flat += hi - lo <= 4 * 12;
        }
        if (counts) steps.clear();
    }
};

struct Stats {
    double square{}, temporal{}, edge{}, targetEdge{};
    uint64_t jumps{}, severe{}, onset{}, rgb24{}, rgb96{};
    EdgeCounts edges;
    int different{}, peak{}, x{}, y{}, peakFrame{};
    bool entryChanged{};
    // Locate a useful crop even if the single highest error is isolated.
    std::array<uint64_t, 16 * 9> tiles{};
    void add(const Image& frame, const Image& reference, const Image& previous,
             const Image& previousTarget, int index, const Segment& segment, EdgeBatch& batch) {
        const auto w = frame.width, h = frame.height;
        const bool pair = index != segment.first;
        if (index && changed(frame, previous)) {
            if (pair)
                ++different;
            else
                entryChanged = true;
        }
        for (uint32_t row = 2; row + 2 < h; ++row)
            for (uint32_t col = 2; col + 2 < w; ++col) {
                size_t i  = size_t(row) * w + col;
                int error = brightness(frame, i) - brightness(reference, i);
                square += error * error;
                edge += gradient(frame, i);
                targetEdge += gradient(reference, i);
                if (!index) continue;
                const int prior = brightness(previousTarget, i);
                const int delta = std::abs(error - (brightness(previous, i) - prior));
                if (segment.moving) {
                    // A color flash can have zero change in brightness.
                    int channel = 0;
                    for (size_t j = 4 * i; j < 4 * i + 3; ++j) {
                        const int d = int(frame.rgba[j]) - reference.rgba[j] -
                                      int(previous.rgba[j]) + previousTarget.rgba[j];
                        channel = std::max(channel, std::abs(d));
                    }
                    rgb24 += channel > 24;
                    rgb96 += channel > 96;
                    const int target = brightness(reference, i);
                    if (std::abs(prior - target) > 4 * 48) {
                        const int direction = prior > target ? 1 : -1;
                        batch.steps.push_back({i, target, direction, direction * error});
                    }
                }
                // Keep the first step separate from the within-segment pairs.
                if (!pair) {
                    if (delta > 4 * 24) ++onset;
                    continue;
                }
                temporal += delta * delta;
                if (delta > 4 * 24) ++jumps;
                if (delta > 4 * 96) ++severe;
                tiles[16 * (row * 9 / h) + col * 16 / w] += uint64_t(delta * delta);
                if (delta > peak) {
                    peak      = delta;
                    x         = int(col);
                    y         = int(row);
                    peakFrame = index;
                }
            }
    }
    void print(const std::string& track, const Segment& s, int side, const Image& image) const {
        const int pairs     = s.last - s.first;
        const double pixels = double(image.width - 4) * (image.height - 4);
        auto cell           = std::max_element(tiles.begin(), tiles.end()) - tiles.begin();
        const auto cx       = peak ? (2 * (cell % 16) + 1) * image.width / 32 : image.width / 2;
        const auto cy       = peak ? (2 * (cell / 16) + 1) * image.height / 18 : image.height / 2;
        std::cout << track << ',' << s.name << ',' << (side ? "after" : "before") << ','
                  << image.width << ',' << image.height << ',' << pairs << ',' << different << ','
                  << std::sqrt(square / ((pairs + 1) * pixels)) / 4 << ','
                  << std::sqrt(temporal / (pairs * pixels)) / 4 << ',' << jumps << ',' << severe
                  << ',' << onset << ',' << peak * .25 << ',' << x << ',' << y << ','
                  << (peak ? peakFrame : s.first) << ',' << cx << ',' << cy << ',';
        if (targetEdge > 0) std::cout << std::sqrt(edge / targetEdge);
        std::cout << ',' << entryChanged << ',' << rgb24 << ',' << rgb96 << ',' << edges.eligible
                  << ',' << edges.over24 << ',' << edges.over48 << ',' << edges.moving << ','
                  << edges.flat << ',' << edges.peak * .25 << ',' << edges.x << ',' << edges.y
                  << ',' << edges.frame << '\n';
    }
};
void score(const fs::path& before, const fs::path& after, const fs::path& reference,
           const std::string& track) {
    Image target, oldTarget;
    int pose = -1;
    Image previous[2];
    Stats stats[std::size(segments)][2];
    EdgeBatch pending[2][2];
    for (size_t phase = 0; phase < std::size(segments); ++phase) {
        const auto& segment = segments[phase];
        for (int index = segment.first; index <= segment.last; ++index) {
            const int next     = std::clamp(index - 15, 0, 24);
            const bool newPose = next != pose;
            if (newPose) {
                oldTarget = std::move(target);
                target    = read(reference, track, next);
                pose      = next;
            }
            for (int side = 0; side < 2; ++side) {
                auto sample = read(side ? after : before, track, index);
                if (sample.width != target.width || sample.height != target.height ||
                    (index && (sample.width != previous[side].width ||
                               sample.height != previous[side].height)))
                    throw std::runtime_error(
                        "Image dimensions changed or the reference does not match");
                // Finish the steps from two frames ago before reusing their batch.
                auto& batch = pending[side][index % 2];
                batch.follow(sample, target, segment.moving, &stats[batch.segment][side].edges);
                pending[side][1 - index % 2].follow(sample, target, segment.moving, nullptr);
                batch.segment = phase;
                batch.start   = index;
                stats[phase][side].add(sample, target, previous[side], newPose ? oldTarget : target,
                                       index, segment, batch);
                previous[side] = std::move(sample);
            }
        }
    }
    for (size_t phase = 0; phase < std::size(segments); ++phase)
        for (int side = 0; side < 2; ++side)
            stats[phase][side].print(track, segments[phase], side, target);
}
}  // namespace
int main(int argc, char** argv) try {
    if (argc != 4) throw std::invalid_argument("Usage: temporal_score BEFORE AFTER REFERENCE");
    std::cout << "path,segment,build,width,height,pairs,changed,rmse,flicker_rms,over24,over96,"
                 "first_over24,peak,peak_x,peak_y,peak_frame,crop_x,crop_y,gradient_ratio,"
                 "first_changed,rgb24,rgb96,edge_samples,edge24,edge48,edge24_moving,edge24_flat,"
                 "edge_peak,edge_peak_x,edge_peak_y,edge_peak_frame\n"
              << std::setprecision(9);
    for (const auto* path : {"frame", "controls"})
        score(argv[1], argv[2], argv[3], path);
    return 0;
} catch (const std::exception& e) {
    std::cerr << "temporal_score: " << e.what() << "\n";
    return 1;
}
