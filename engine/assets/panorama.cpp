#include "assets/panorama.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <span>
#include <sstream>
#include <utility>

namespace assets {
namespace {
bool line(std::ifstream& in, std::string& text) {
    char buffer[1024];
    if (!in.getline(buffer, sizeof(buffer))) return false;
    text = buffer;
    if (text.ends_with('\r')) text.pop_back();
    return true;
}

bool scanline(std::ifstream& in, std::span<engine::Vec3> pixels, std::vector<uint8_t>& channels) {
    const auto w = pixels.size();
    std::array<uint8_t, 4> header;
    if (!in.read(reinterpret_cast<char*>(header.data()), 4) || header[0] != 2 || header[1] != 2 ||
        size_t(header[2]) * 256 + header[3] != w)
        return false;
    // Radiance stores four independent RLE streams, one for each RGBE channel.
    for (size_t c = 0; c < 4; ++c) {
        for (size_t i = 0; i < w;) {
            const int code = in.get();
            if (code <= 0) return false;
            const size_t count = code > 128 ? code - 128 : code;
            if (count > w - i) return false;
            auto* dst = channels.data() + c * w + i;
            if (code > 128) {
                const int v = in.get();
                if (v < 0) return false;
                std::fill_n(dst, count, uint8_t(v));
            } else if (!in.read(reinterpret_cast<char*>(dst), std::streamsize(count)))
                return false;
            i += count;
        }
    }
    for (size_t i = 0; i < w; ++i) {
        const int exponent = channels[3 * w + i];
        const float scale  = exponent ? std::ldexp(1.f, exponent - 136) : 0.f;
        pixels[i] = {channels[i] * scale, channels[w + i] * scale, channels[2 * w + i] * scale};
    }
    return true;
}
}  // namespace

bool load_panorama(const std::filesystem::path& file, Panorama& out, std::string& error) {
    auto fail = [&](const char* why) {
        error = file.string() + ": " + why;
        return false;
    };
    std::ifstream in(file, std::ios::binary);
    std::string s;
    if (!line(in, s) || (s != "#?RADIANCE" && s != "#?RGBE"))
        return fail("expected a Radiance HDR file");
    bool rgbe = false;
    for (int count = 0; count < 128; ++count) {
        if (!line(in, s)) return fail("incomplete HDR header");
        if (s.empty()) break;
        if (s.starts_with("FORMAT=")) rgbe = s == "FORMAT=32-bit_rle_rgbe";
    }
    if (!s.empty() || !rgbe || !line(in, s)) return fail("expected RGBE scanlines");
    Panorama panorama;
    std::string y, x;
    std::istringstream size(s);
    if (!(size >> y >> panorama.height >> x >> panorama.width) || y != "-Y" || x != "+X" ||
        panorama.width < 8 || panorama.width > 8192 || panorama.height != panorama.width / 2 ||
        panorama.width % 2)
        return fail("expected a -Y +X, 2:1 panorama up to 8192 x 4096");
    const size_t w = panorama.width;
    std::vector<uint8_t> channels(4 * w);
    panorama.pixels.resize(w * panorama.height);
    for (size_t row = 0; row < panorama.height; ++row) {
        if (!scanline(in, std::span(panorama.pixels).subspan(row * w, w), channels))
            return fail("invalid or truncated HDR scanline");
    }
    out = std::move(panorama);
    error.clear();
    return true;
}
}  // namespace assets
