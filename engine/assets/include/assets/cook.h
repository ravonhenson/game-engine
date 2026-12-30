#pragma once
#include "assets/cooked.h"
#include "assets/library.h"

namespace assets {
// The platform decodes PNG/JPEG pixels. No window or graphics device is opened.
bool read_texture(const std::filesystem::path& file, TextureUse use, bool compress,
                  TextureData& out, std::string& error);
bool read_texture(const EmbeddedImage& image, TextureUse use, bool compress, TextureData& out,
                  std::string& error);

// Resolve and prefilter textures exactly once per image and usage in a model.
// The returned model owns everything it needs, including the mip chains.
bool prepare_model(const Source& source, const Catalog& catalog, bool compress, Model& out,
                   std::string& error, bool materials = true);
bool cook(const Source& source, const Catalog& catalog, const std::filesystem::path& output,
          bool compress, std::string& error, bool materials = true);
}  // namespace assets
