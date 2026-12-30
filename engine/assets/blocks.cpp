#include "blocks.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace assets::blocks {
namespace {
using Pixel = std::array<uint8_t, 4>;
using Block = std::array<Pixel, 16>;
using Color = std::array<float, 3>;

void store(uint8_t* dst, uint64_t n, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i)
        dst[i] = uint8_t(n >> (8 * i));
}
uint64_t load(const uint8_t* src, unsigned bytes) {
    uint64_t n = 0;
    for (unsigned i = 0; i < bytes; ++i)
        n |= uint64_t(src[i]) << (8 * i);
    return n;
}

std::array<uint8_t, 8> ramp(int a, int b) {
    std::array<uint8_t, 8> result{uint8_t(a), uint8_t(b)};
    const int steps = a > b ? 7 : 5;
    for (int i = 1; i < steps; ++i)
        result[i + 1] = uint8_t(((steps - i) * a + i * b + steps / 2) / steps);
    if (a <= b) result[7] = 255;
    return result;
}

// BC3 stores opacity as one BC4 channel. BC5 stores two of them for normal X/Y.
void encode_channel(const Block& block, int k, uint8_t* dst) {
    int low = 255, high = 0;
    for (const auto& p : block) {
        low  = std::min(low, int(p[k]));
        high = std::max(high, int(p[k]));
    }
    dst[0]        = uint8_t(high);
    dst[1]        = uint8_t(low);
    uint64_t bits = 0;
    if (high != low) {
        for (int i = 0; i < 16; ++i) {
            const auto level =
                unsigned(((high - block[i][k]) * 7 + (high - low) / 2) / (high - low));
            const auto index = level == 0 ? 0 : level == 7 ? 1 : level + 1;
            bits |= uint64_t(index) << (3 * i);
        }
    }
    store(dst + 2, bits, 6);
}
void decode_channel(Block& block, int k, const uint8_t* src) {
    const auto palette = ramp(src[0], src[1]);
    const auto bits    = load(src + 2, 6);
    for (int i = 0; i < 16; ++i)
        block[i][k] = palette[(bits >> (3 * i)) & 7];
}

uint16_t rgb565(const Color& c) {
    auto q = [](float v, int max) { return int(std::clamp(v, 0.f, 255.f) * max / 255.f + .5f); };
    return uint16_t(q(c[0], 31) * 2048 + q(c[1], 63) * 32 + q(c[2], 31));
}
Pixel expand(int c) {
    const int r = c >> 11, g = (c >> 5) & 63, b = c & 31;
    return {uint8_t((r << 3) | (r >> 2)), uint8_t((g << 2) | (g >> 4)),
            uint8_t((b << 3) | (b >> 2)), 255};
}

std::array<Pixel, 4> palette(int a, int b, bool bc1) {
    std::array<Pixel, 4> p{expand(a), expand(b)};
    for (int k = 0; k < 3; ++k) {
        if (bc1 && a <= b)
            p[2][k] = uint8_t((p[0][k] + p[1][k]) / 2);
        else {
            p[2][k] = uint8_t((2 * p[0][k] + p[1][k] + 1) / 3);
            p[3][k] = uint8_t((p[0][k] + 2 * p[1][k] + 1) / 3);
        }
    }
    p[2][3] = p[3][3] = 255;
    return p;
}
int distance(const Pixel& a, const Pixel& b) {
    int sum = 0;
    for (int k = 0; k < 3; ++k) {
        const int delta = int(a[k]) - b[k];
        sum += delta * delta;
    }
    return sum;
}

void encode_color(const Block& block, uint8_t* dst) {
    // Start with two distant colors, preserving the correlation between RGB
    // channels. Refit the endpoints to their assigned 2-bit interpolation weights.
    auto farthest = [&](const Pixel& pivot) {
        int best = -1;
        Pixel result{};
        for (const auto& p : block) {
            const int d = distance(p, pivot);
            if (d > best) {
                best   = d;
                result = p;
            }
        }
        return result;
    };
    auto p = farthest(block[0]), q = farthest(p);
    Color a{}, b{};
    for (int k = 0; k < 3; ++k) {
        a[k] = p[k];
        b[k] = q[k];
    }
    int best = std::numeric_limits<int>::max();
    for (int pass = 0; pass < 3; ++pass) {
        int u = rgb565(a), v = rgb565(b);
        if (u < v) std::swap(u, v);
        if (u == v) {
            if (u < 65535)
                ++u;
            else
                --v;
        }
        const auto colors = palette(u, v, false);
        uint32_t bits     = 0;
        int error = 0, aa = 0, ab = 0, bb = 0;
        Color ac{}, bc{};
        constexpr int weight[] = {3, 0, 2, 1};
        for (int i = 0; i < 16; ++i) {
            unsigned index = 0;
            int minimum    = distance(block[i], colors[0]);
            for (unsigned j = 1; j < 4; ++j) {
                const auto d = distance(block[i], colors[j]);
                if (d < minimum) {
                    minimum = d;
                    index   = j;
                }
            }
            bits |= index << (2 * i);
            error += minimum;
            const int x = weight[index], y = 3 - x;
            aa += x * x;
            ab += x * y;
            bb += y * y;
            for (int k = 0; k < 3; ++k) {
                ac[k] += 3 * x * block[i][k];
                bc[k] += 3 * y * block[i][k];
            }
        }
        if (error >= best) break;
        best = error;
        store(dst, u, 2);
        store(dst + 2, v, 2);
        store(dst + 4, bits, 4);
        const int det = aa * bb - ab * ab;
        if (!det || !error) break;
        for (int k = 0; k < 3; ++k) {
            a[k] = (ac[k] * bb - bc[k] * ab) / det;
            b[k] = (bc[k] * aa - ac[k] * ab) / det;
        }
    }
}

void decode_color(Block& block, const uint8_t* src, bool bc1) {
    const auto colors = palette(int(load(src, 2)), int(load(src + 2, 2)), bc1);
    const auto bits   = load(src + 4, 4);
    for (int i = 0; i < 16; ++i)
        block[i] = colors[(bits >> (2 * i)) & 3];
}
}  // namespace

void encode(Encoding encoding, const Mip& level, std::span<const uint8_t> pixels,
            std::span<uint8_t> output) {
    auto* dst = output.data();
    for (uint32_t y = 0; y < level.height; y += 4)
        for (uint32_t x = 0; x < level.width; x += 4) {
            Block block{};
            for (uint32_t i = 0; i < 16; ++i) {
                const auto row = std::min(y + i / 4, level.height - 1),
                           col = std::min(x + i % 4, level.width - 1);
                std::copy_n(pixels.data() + 4 * (row * level.width + col), 4, block[i].begin());
            }
            if (encoding == Encoding::bc5) {
                encode_channel(block, 0, dst);
                encode_channel(block, 1, dst + 8);
            } else {
                if (encoding == Encoding::bc3) encode_channel(block, 3, dst);
                encode_color(block, dst + (encoding == Encoding::bc3 ? 8 : 0));
            }
            dst += encoding == Encoding::bc1 ? 8 : 16;
        }
}
void decode(Encoding encoding, const Mip& level, std::span<const uint8_t> blocks,
            std::span<uint8_t> output) {
    auto* src = blocks.data();
    for (uint32_t y = 0; y < level.height; y += 4)
        for (uint32_t x = 0; x < level.width; x += 4) {
            Block block{};
            if (encoding == Encoding::bc5) {
                decode_channel(block, 0, src);
                decode_channel(block, 1, src + 8);
                for (auto& p : block) {
                    const float nx = p[0] / 127.5f - 1, ny = p[1] / 127.5f - 1;
                    p[2] =
                        uint8_t(127.5f * std::sqrt(std::max(0.f, 1 - nx * nx - ny * ny)) + 128.f);
                    p[3] = 255;
                }
            } else {
                decode_color(block, src + (encoding == Encoding::bc3 ? 8 : 0),
                             encoding == Encoding::bc1);
                if (encoding == Encoding::bc3) decode_channel(block, 3, src);
            }
            for (uint32_t i = 0; i < 16; ++i) {
                const auto row = y + i / 4, col = x + i % 4;
                if (row < level.height && col < level.width)
                    std::copy_n(block[i].begin(), 4, output.data() + 4 * (row * level.width + col));
            }
            src += encoding == Encoding::bc1 ? 8 : 16;
        }
}
}  // namespace assets::blocks
