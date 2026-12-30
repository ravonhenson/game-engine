#include "assets/cook.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <map>
#include <tuple>
#include <utility>

#include "platform/image.h"

namespace assets {
namespace fs = std::filesystem;
namespace {
// A legacy single-surface DDS already contains GPU-ready blocks, including
// the final 1x1 mip. Derive all offsets from dimensions instead of trusting pitch.
bool read_dds(const fs::path& file, TextureUse use, TextureData& out, std::string& error) {
    auto fail = [&](const char* why) {
        error = file.string() + ": " + why;
        return false;
    };
    std::ifstream stream(file, std::ios::binary | std::ios::ate);
    const auto size = stream.tellg();
    stream.seekg(0);
    std::array<uint8_t, 128> header;
    if (!stream.read(reinterpret_cast<char*>(header.data()), header.size()))
        return fail("missing or truncated DDS header");
    const auto word = [&](unsigned i) {
        return uint32_t(header[i]) | (uint32_t(header[i + 1]) << 8) |
               (uint32_t(header[i + 2]) << 16) | (uint32_t(header[i + 3]) << 24);
    };
    if (std::memcmp(header.data(), "DDS ", 4) || word(4) != 124 || word(76) != 32 ||
        !(word(80) & 4) || word(24) > 1 || word(112))
        return fail("expected a single 2D block-compressed DDS");
    TextureData result{word(16), word(12), use};
    const auto format = std::string_view(reinterpret_cast<const char*>(header.data() + 84), 4);
    if (format == "DXT1" && !(word(80) & 1))
        result.encoding = Encoding::bc1;
    else if (format == "DXT5")
        result.encoding = Encoding::bc3;
    else if (format == "ATI2" || format == "BC5U")
        result.encoding = Encoding::bc5;
    else
        return fail("unsupported DDS format, use opaque DXT1, DXT5 or ATI2/BC5U normals");
    const auto levels = result.layout();
    if (levels.empty()) return fail("invalid DDS dimensions or incompatible material slot");
    const size_t bytes = levels.back().offset + levels.back().bytes;
    if (std::max(1u, word(28)) != levels.size() || size != std::streamoff(header.size() + bytes))
        return fail("DDS requires a complete, tightly packed mip chain");
    result.bytes.resize(bytes);
    if (!stream.read(reinterpret_cast<char*>(result.bytes.data()), std::streamsize(bytes)))
        return fail("truncated DDS payload");
    out = std::move(result);
    error.clear();
    return true;
}

bool decode(const std::string& label, auto input, TextureUse use, bool compress, TextureData& out,
            std::string& error) {
    error.clear();
    platform::Pixels pixels;
    if (!platform::load_image(input, pixels, use != TextureUse::color)) {
        error = label + ": cannot decode image, supply a valid PNG or JPEG up to 8192 x 8192";
        return false;
    }
    out = prepare_texture(pixels.width, pixels.height, use, pixels.rgba, compress);
    return true;
}
}  // namespace

bool read_texture(const fs::path& file, TextureUse use, bool compress, TextureData& out,
                  std::string& error) {
    if (file.extension() == ".dds" || file.extension() == ".DDS")
        return read_dds(file, use, out, error);
    if (file.extension() == texture_extension) {
        TextureData t;
        if (!read_cooked(file, t, error)) return false;
        if (t.use != use) {
            error = file.string() +
                    ": cooked image has a different usage, recook for the correct material slot";
            return false;
        }
        out = std::move(t);
        return true;
    }
    const auto name = file.string();
    return decode(name, name.c_str(), use, compress, out, error);
}
bool read_texture(const EmbeddedImage& image, TextureUse use, bool compress, TextureData& out,
                  std::string& error) {
    return decode("embedded image " + std::to_string(image.index), std::span(image.bytes), use,
                  compress, out, error);
}

bool prepare_model(const Source& source, const Catalog& catalog, bool compress, Model& out,
                   std::string& error, bool materials) {
    Model model;
    if (!load_model(source.filename.c_str(), model, &error, &catalog, materials)) return false;
    using Key = std::tuple<std::string, std::optional<size_t>, TextureUse>;
    std::map<Key, std::shared_ptr<const PreparedImage>> images;
    for (size_t i = 0; i < model.size(); ++i) {
        auto& p = model.primitives[i];
        for (size_t slot = 0; slot < p.maps.size(); ++slot) {
            auto& image = p.embedded[slot];
            auto& path  = p.maps[slot];
            if (!image && path.empty()) continue;
            const auto context =
                source.id + ", primitive " + std::to_string(i) + ", " + map_names[slot] + ": ";
            std::optional<Source> file;
            if (!image) {
                file = catalog.identify(path);
                if (!file) {
                    error = context + "missing image or path outside the asset root: " + path;
                    return false;
                }
            }
            const auto use = texture_use(slot);
            const Key key{file ? file->id : source.id,
                          image ? std::optional{image->index} : std::nullopt, use};
            auto& value = images[key];
            if (!value) {
                auto next   = std::make_shared<PreparedImage>();
                next->index = images.size() - 1;
                const bool ok =
                    image ? read_texture(*image, use, compress, next->texture, error)
                          : read_texture(file->filename, use, compress, next->texture, error);
                if (!ok) {
                    error = context + error;
                    return false;
                }
                if (!compress && next->texture.encoding != Encoding::rgba8)
                    next->texture = decompress(next->texture);
                value = std::move(next);
            }
            p.prepared[slot] = value;
            image.reset();
            path.clear();
        }
    }
    out = std::move(model);
    return true;
}

bool cook(const Source& source, const Catalog& catalog, const fs::path& output, bool compress,
          std::string& error, bool materials) {
    if (output.extension() == model_extension) {
        Model model;
        return prepare_model(source, catalog, compress, model, error, materials) &&
               write_cooked(output, model, error);
    }
    if (output.extension() == texture_extension) {
        TextureData texture;
        if (!read_texture(source.filename, TextureUse::color, compress, texture, error))
            return false;
        if (!compress && texture.encoding != Encoding::rgba8) texture = decompress(texture);
        return write_cooked(output, texture, error);
    }
    error = output.string() + ": expected .emodel for models or .etex for color textures";
    return false;
}
}  // namespace assets
