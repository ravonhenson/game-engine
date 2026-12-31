#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>

#include "engine/path_tracer.h"
#ifdef PATH_ASSET_IO
#include "platform/image.h"
#endif

namespace reference {
namespace fs = std::filesystem;
using engine::Vec3;
using engine::trace::Image;
inline float luminance(Vec3 v) {
    return engine::dot(v, {.2126f, .7152f, .0722f});
}
inline double mean(const Image& image) {
    double total = 0;
    for (auto p : image.pixels)
        total += luminance(p);
    return total / image.pixels.size();
}
inline uint8_t display(float radiance, float exposure) {
    // Same fitted curve as resolve.glsl, followed by the sRGB display transfer.
    const double x = double(exposure) * std::max(0.f, radiance);
    const double a = std::clamp(x * (2.51 * x + .03) / (x * (2.43 * x + .59) + .14), 0., 1.);
    return uint8_t(
        std::lround(255 * (a <= .0031308 ? 12.92 * a : 1.055 * std::pow(a, 1 / 2.4) - .055)));
}
#ifdef PATH_ASSET_IO
inline void savePreview(const fs::path& base, const Image& image, float exposure) {
    std::vector<uint8_t> bgra;
    bgra.reserve(image.pixels.size() * 4);
    for (const auto& p : image.pixels) {
        bgra.push_back(display(p.z, exposure));
        bgra.push_back(display(p.y, exposure));
        bgra.push_back(display(p.x, exposure));
        bgra.push_back(255);
    }
    if (!platform::save_bgra((base.string() + ".png").c_str(), image.width, image.height,
                             bgra.data()))
        throw std::runtime_error("Failed to write preview " + base.string());
}
#endif
inline void save(const fs::path& base, const Image& image, float exposure) {
    // PFM stores native floats, bottom row first. The scale sign marks byte order.
    static_assert(sizeof(Vec3) == 12 && std::numeric_limits<float>::is_iec559);
    std::ofstream file;
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file.open(base.string() + ".pfm", std::ios::binary);
    file << "PF\n"
         << image.width << " " << image.height << "\n"
         << (std::endian::native == std::endian::little ? "-1.0\n" : "1.0\n");
    for (uint32_t y = image.height; y-- > 0;) {
        auto* row = image.pixels.data() + size_t(y) * image.width;
        file.write(reinterpret_cast<const char*>(row), sizeof(Vec3) * image.width);
    }
    file.close();
#ifdef PATH_ASSET_IO
    savePreview(base, image, exposure);
#endif
}

struct Error {
    uint64_t count{};
    double sum{}, mae{}, maximum{}, ref{}, test{};
    void add(Vec3 a, Vec3 b) {
        ++count;
        ref += luminance(a);
        test += luminance(b);
        for (double x : {double(a.x) - b.x, double(a.y) - b.y, double(a.z) - b.z}) {
            sum += x * x;
            mae += std::abs(x);
            maximum = std::max(maximum, std::abs(x));
        }
    }
    void write(std::ostream& out, const char* label) const {
        if (!count) throw std::runtime_error("No common opaque pixels in comparison");
        out << label << ',' << count << ',' << std::sqrt(sum / (3 * count)) << ','
            << mae / (3 * count) << ',' << maximum << ',' << ref / count << ',' << test / count
            << '\n';
    }
};
inline Image difference(const Image& a, const Image& b, bool absolute) {
    Image out{a.width, a.height, {}};
    out.pixels.reserve(a.pixels.size());
    for (size_t i = 0; i < a.pixels.size(); ++i) {
        auto p = a.pixels[i] + b.pixels[i] * -1;
        if (absolute) p = {std::abs(p.x), std::abs(p.y), std::abs(p.z)};
        out.pixels.push_back(p);
    }
    return out;
}
}  // namespace reference
