#include "assets/texture.h"

#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

#define CHECK(...)                                                              \
    do {                                                                        \
        if (!(__VA_ARGS__)) {                                                   \
            std::cerr << "texture line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                           \
        }                                                                       \
    } while (false)

int main() {
    using namespace assets;
    const uint8_t pair[] = {0, 0, 0, 0, 255, 255, 255, 255};
    auto color           = prepare_texture(2, 1, TextureUse::color, pair);
    auto linear          = prepare_texture(2, 1, TextureUse::data, pair);
    CHECK(color.valid() && color.bytes[8] == 188 && color.bytes[11] == 128);
    CHECK(linear.valid() && linear.bytes[8] == 128 && linear.bytes[11] == 128);
    const uint8_t odd[] = {0, 0, 0, 255, 0, 0, 0, 255, 255, 0, 0, 255};
    CHECK(prepare_texture(1, 3, TextureUse::data, odd).bytes[12] == 85);
    const uint8_t axes[] = {255, 128, 128, 255, 128, 255, 128, 255};
    const auto normal    = prepare_texture(2, 1, TextureUse::normal, axes);
    CHECK(normal.bytes[8] == 218 && normal.bytes[9] == 218);
    CHECK(!TextureData{65535, 1}.valid());
    try {
        (void)prepare_texture(1, 2, TextureUse::color, odd);
        CHECK(false);
    } catch (const std::invalid_argument&) {
    }
    // Exercise partial blocks, mip tails, sRGB and both scalar channel modes.
    for (auto encoding : {Encoding::bc1, Encoding::bc3, Encoding::bc5}) {
        std::vector<uint8_t> pixels;
        for (int y = 0; y < 17; ++y)
            for (int x = 0; x < 33; ++x) {
                const float nx = (x - 16) * .03f, ny = (y - 8) * .055f;
                pixels.push_back(uint8_t(128 + nx * 127));
                pixels.push_back(uint8_t(128 + ny * 127));
                pixels.push_back(uint8_t(128 + 127 * std::sqrt(1 - nx * nx - ny * ny)));
                pixels.push_back(encoding == Encoding::bc3 ? uint8_t(x * 7) : 255);
            }
        const auto use     = encoding == Encoding::bc5 ? TextureUse::normal : TextureUse::color;
        const auto texture = prepare_texture(33, 17, use, pixels, true);
        CHECK(texture.valid() && texture.encoding == encoding &&
              texture.bytes.size() < pixels.size() / 2);
        const auto levels = texture.layout();
        CHECK(levels.size() == 6 && levels.back().width == 1 && levels.back().height == 1);
        CHECK(levels[1].offset == 9 * 5 * (encoding == Encoding::bc1 ? 8 : 16));
        const auto restored = decompress(texture), original = prepare_texture(33, 17, use, pixels);
        CHECK(restored.valid() && restored.bytes.size() == original.bytes.size());
        double mse = 0;
        for (size_t i = 0; i < original.bytes.size(); ++i) {
            const auto d = int(restored.bytes[i]) - int(original.bytes[i]);
            mse += d * d;
        }
        CHECK(std::sqrt(mse / original.bytes.size()) < 6);
        CHECK(prepare_texture(33, 17, TextureUse::data, pixels, true).encoding == Encoding::rgba8);
    }
}
