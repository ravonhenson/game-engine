#include "assets/texture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

#include "blocks.h"

namespace assets {
std::vector<Mip> TextureData::layout() const {
    if (!width || !height || width > 8192 || height > 8192 || use > TextureUse::data ||
        encoding > Encoding::bc5 || (encoding == Encoding::bc5 && use != TextureUse::normal) ||
        ((encoding == Encoding::bc1 || encoding == Encoding::bc3) && use == TextureUse::normal))
        return {};
    uint32_t w = width, h = height;
    size_t offset = 0;
    std::vector<Mip> levels;
    for (;;) {
        const size_t bytes = encoding == Encoding::rgba8 ? size_t(w) * h * 4
                                                         : size_t((w + 3) / 4) * ((h + 3) / 4) *
                                                               (encoding == Encoding::bc1 ? 8 : 16);
        levels.push_back({w, h, offset, bytes});
        if (w == 1 && h == 1) return levels;
        offset += bytes;
        w = std::max(1u, w / 2);
        h = std::max(1u, h / 2);
    }
}
bool TextureData::valid() const {
    const auto mips = layout();
    return !mips.empty() && mips.back().offset + mips.back().bytes == bytes.size();
}
namespace {
uint8_t unorm(float v) {
    return static_cast<uint8_t>(std::clamp(v * 255.f + .5f, 0.f, 255.f));
}
struct ColorTables {
    float linear[256];
    uint8_t srgb[4097];
    ColorTables() {
        for (int i = 0; i < 256; ++i) {
            const float x = i / 255.f;
            linear[i]     = x <= .04045f ? x / 12.92f : std::pow((x + .055f) / 1.055f, 2.4f);
        }
        for (int i = 0; i <= 4096; ++i) {
            const float x = i / 4096.f;
            srgb[i] = unorm(x <= .0031308f ? 12.92f * x : 1.055f * std::pow(x, 1 / 2.4f) - .055f);
        }
    }
};

// Exact box coverage. In an odd dimension, both adjacent output pixels can
// share the middle input pixel. The last row and column always contribute.
void filter(TextureUse use, std::span<const uint8_t> src, const Mip& from, std::span<uint8_t> dst,
            const Mip& to) {
    static const ColorTables lut;
    const auto w = to.width, h = to.height;
    for (uint32_t y = 0; y < h; ++y) {
        const auto top = y * from.height, bottom = top + from.height;
        for (uint32_t x = 0; x < w; ++x) {
            const auto left = x * from.width, right = left + from.width;
            float sum[4]{};
            for (auto j = top / h; j * h < bottom; ++j) {
                const auto dy = std::min(bottom, (j + 1) * h) - std::max(top, j * h);
                for (auto i = left / w; i * w < right; ++i) {
                    const auto dx      = std::min(right, (i + 1) * w) - std::max(left, i * w);
                    const float weight = float(dx * dy);
                    const auto* p      = src.data() + 4 * (j * from.width + i);
                    for (unsigned k = 0; k < 3; ++k)
                        sum[k] +=
                            weight * (use == TextureUse::color ? lut.linear[p[k]] : p[k] / 255.f);
                    sum[3] += weight * (p[3] / 255.f);
                }
            }
            for (auto& v : sum)
                v /= float(from.width * from.height);
            if (use == TextureUse::normal) {
                const float a = 2 * sum[0] - 1, b = 2 * sum[1] - 1, c = 2 * sum[2] - 1;
                const float len = std::sqrt(a * a + b * b + c * c);
                sum[0]          = len > 1e-6f ? .5f + .5f * a / len : .5f;
                sum[1]          = len > 1e-6f ? .5f + .5f * b / len : .5f;
                sum[2]          = len > 1e-6f ? .5f + .5f * c / len : 1.f;
            }
            auto* out = dst.data() + 4 * (y * w + x);
            for (unsigned k = 0; k < 3; ++k)
                out[k] = use == TextureUse::color
                             ? lut.srgb[std::clamp(int(sum[k] * 4096.f + .5f), 0, 4096)]
                             : unorm(sum[k]);
            out[3] = unorm(sum[3]);
        }
    }
}
}  // namespace

TextureData prepare_texture(uint32_t w, uint32_t h, TextureUse use, std::span<const uint8_t> rgba,
                            bool compress) {
    TextureData result{w, h, use};
    const auto raw = result.layout();
    if (raw.empty() || rgba.size() != raw.front().bytes)
        throw std::invalid_argument("Expected an RGBA8 image up to 8192 x 8192");
    // A single BC block can exceed the source size for tiny textures. Preserve
    // small palettes and packed channels whose components are unrelated.
    if (compress && w >= 4 && h >= 4) {
        if (use == TextureUse::color) {
            result.encoding = Encoding::bc1;
            for (size_t i = 3; i < rgba.size(); i += 4)
                if (rgba[i] != 255) {
                    result.encoding = Encoding::bc3;
                    break;
                }
        } else if (use == TextureUse::normal) {
            result.encoding = Encoding::bc5;
            for (size_t i = 2; i < rgba.size(); i += 4)
                if (rgba[i] < 127) {
                    result.encoding = Encoding::rgba8;
                    break;
                }
        }
    }
    const auto levels = result.layout();
    result.bytes.resize(levels.back().offset + levels.back().bytes);
    std::vector<uint8_t> previous;
    for (size_t i = 0; i < levels.size(); ++i) {
        const auto& mip = levels[i];
        auto dst        = std::span(result.bytes).subspan(mip.offset, mip.bytes);
        if (result.encoding == Encoding::rgba8) {
            if (!i)
                std::copy(rgba.begin(), rgba.end(), dst.begin());
            else
                filter(use, std::span(result.bytes).subspan(raw[i - 1].offset, raw[i - 1].bytes),
                       raw[i - 1], dst, mip);
        } else {
            if (i) {
                std::vector<uint8_t> next(raw[i].bytes);
                filter(use, rgba, raw[i - 1], next, mip);
                previous = std::move(next);
                rgba     = previous;
            }
            blocks::encode(result.encoding, mip, rgba, dst);
        }
    }
    return result;
}

std::vector<uint8_t> base_pixels(const TextureData& source) {
    if (!source.valid()) throw std::invalid_argument("Invalid texture mip chain");
    const auto pixels = size_t(source.width) * source.height * 4;
    if (source.encoding == Encoding::rgba8)
        return {source.bytes.begin(), source.bytes.begin() + pixels};
    const auto encoded = source.layout().front();
    std::vector<uint8_t> data(pixels);
    blocks::decode(source.encoding, {source.width, source.height, 0, pixels},
                   std::span(source.bytes).first(encoded.bytes), data);
    return data;
}

TextureData decompress(const TextureData& source) {
    if (!source.valid()) throw std::invalid_argument("Invalid texture mip chain");
    if (source.encoding == Encoding::rgba8) return source;
    TextureData result{source.width, source.height, source.use};
    const auto levels = result.layout(), encoded = source.layout();
    result.bytes.resize(levels.back().offset + levels.back().bytes);
    for (size_t i = 0; i < levels.size(); ++i)
        blocks::decode(source.encoding, levels[i],
                       std::span(source.bytes).subspan(encoded[i].offset, encoded[i].bytes),
                       std::span(result.bytes).subspan(levels[i].offset, levels[i].bytes));
    return result;
}
}  // namespace assets
