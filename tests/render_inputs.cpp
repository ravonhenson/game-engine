// Offline format checks. The large remote samples are never test dependencies.
#include <array>
#include <fstream>
#include <iostream>
#include <string>

#include "assets/cook.h"
#include "assets/panorama.h"
#include "embedded_fixture.h"

namespace fs = std::filesystem;
#define CHECK(...)                                                                         \
    do {                                                                                   \
        if (!(__VA_ARGS__)) {                                                              \
            std::cerr << "render inputs line " << __LINE__ << ": " << #__VA_ARGS__ << "\n" \
                      << error << "\n";                                                    \
            return 1;                                                                      \
        }                                                                                  \
    } while (false)

static std::string dds(const char* format) {
    std::string data(128, 0);
    data.replace(0, 4, "DDS ");
    data[4]  = 124;
    data[12] = data[16] = 4;
    data[28]            = 3;
    data[76]            = 32;
    data[80]            = 4;
    data.replace(84, 4, format);
    const auto size = std::string_view(format) == "DXT1" ? 8 : 16;
    for (int i = 0; i < 3; ++i)
        data.append(size, char(i + 1));
    return data;
}

static std::string sky() {
    std::string bytes = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 4 +X 8\n";
    for (unsigned row = 0; row < 4; ++row) {
        const unsigned char data[] = {2,
                                      2,
                                      0,
                                      8,
                                      136,
                                      128,
                                      136,
                                      64,
                                      8,
                                      32,
                                      31,
                                      30,
                                      29,
                                      28,
                                      27,
                                      26,
                                      25,
                                      136,
                                      static_cast<unsigned char>(129 + row)};
        bytes.append(reinterpret_cast<const char*>(data), sizeof(data));
    }
    return bytes;
}

int main() {
    using namespace assets;
    const fs::path root = FIXTURE_DIR;
    fixture::write(root);
    std::string error;
    const auto file = root / "image.dds";
    auto write      = [&](const fs::path& path, const std::string& data) {
        std::ofstream(path, std::ios::binary) << data;
    };
    TextureData texture;
    for (auto code : {"DXT1", "DXT5", "ATI2"}) {
        write(file, dds(code));
        const bool normal   = std::string_view(code) == "ATI2";
        const auto encoding = normal                             ? Encoding::bc5
                              : std::string_view(code) == "DXT1" ? Encoding::bc1
                                                                 : Encoding::bc3;
        CHECK(read_texture(file, normal ? TextureUse::normal : TextureUse::data, true, texture,
                           error));
        CHECK(texture.encoding == encoding && texture.valid() && texture.layout().size() == 3);
        CHECK(texture.bytes.front() == 1 && texture.bytes.back() == 3 &&
              decompress(texture).valid());
        CHECK(!read_texture(file, normal ? TextureUse::color : TextureUse::normal, true, texture,
                            error));
    }
    for (int i = 0; i < 6; ++i) {
        auto malformed = dds("DXT5");
        if (i == 0) malformed.pop_back();
        if (i == 1) malformed[112] = 1;
        if (i == 2) malformed[28] = 1;
        if (i == 3) malformed[0] = 'X';
        if (i == 4) malformed[16] = 0;
        if (i == 5) malformed.replace(84, 4, "DX10");
        write(file, malformed);
        CHECK(!read_texture(file, TextureUse::data, true, texture, error) &&
              error.find("DDS") != std::string::npos);
    }
    // One BC3 file in both sRGB and linear slots, with only a DDS extension
    // source. Each usage has a separate GPU format, while matching usages share.
    write(file, dds("DXT5"));
    std::ifstream stream(root / "assembly.gltf");
    std::string gltf((std::istreambuf_iterator<char>(stream)), {});
    gltf.replace(gltf.find("color.png"), 9, "image.dds");
    const std::string ref = R"("source":0)";
    gltf.replace(gltf.find(ref), ref.size(), R"("extensions":{"MSFT_texture_dds":{"source":0}})");
    gltf.insert(
        1, R"("extensionsUsed":["MSFT_texture_dds"],"extensionsRequired":["MSFT_texture_dds"],)");
    gltf.insert(gltf.find(R"("pbrMetallicRoughness")"),
                R"("alphaMode":"MASK","alphaCutoff":0.25,)");
    write(root / "maps.gltf", gltf);
    const Catalog catalog(root);
    const auto source = catalog.resolve("maps.gltf");
    CHECK(source);
    Model scene;
    CHECK(prepare_model(*source, catalog, true, scene, error));
    const auto& p = scene.front();
    CHECK(p.alpha.mode == engine::AlphaMode::mask && p.alpha.cutoff == .25f);
    CHECK(p.prepared[0] != p.prepared[2] && p.prepared[2] == p.prepared[3]);
    CHECK(p.prepared[0]->texture.encoding == Encoding::bc3 &&
          p.prepared[0]->texture.use == TextureUse::color);
    CHECK(p.prepared[2]->texture.use == TextureUse::data &&
          p.prepared[2]->texture.bytes == p.prepared[0]->texture.bytes);
    CHECK(cook(*source, catalog, root / "maps.emodel", false, error));
    Model raw;
    CHECK(read_cooked(root / "maps.emodel", raw, error) &&
          raw.front().prepared[0]->texture.encoding == Encoding::rgba8);
    gltf.replace(gltf.find(ref), ref.size(), R"("source":123)");
    write(root / "maps.gltf", gltf);
    CHECK(!prepare_model(*source, catalog, true, scene, error) &&
          error.find("MSFT_texture_dds") != std::string::npos);

    const auto hdr = root / "sky.hdr";
    write(hdr, sky());
    Panorama image;
    CHECK(load_panorama(hdr, image, error));
    CHECK(image.width == 8 && image.height == 4 && image.pixels[0] == engine::Vec3{1, .5f, .25f});
    CHECK(image.pixels[7].z == 25.f / 128 && image.pixels[24].x == 8.f);
    for (int i = 0; i < 4; ++i) {
        auto bad = sky();
        if (i == 0) bad.pop_back();
        if (i == 1) bad[bad.find("+X 8") + 3] = '9';
        if (i == 2) bad[bad.find("+X 8") + 9] = char(137);  // run crosses row boundary
        if (i == 3) bad[0] = '!';
        write(hdr, bad);
        CHECK(!load_panorama(hdr, image, error) && !error.empty() && image.pixels[0].x == 1);
    }
    return 0;
}
