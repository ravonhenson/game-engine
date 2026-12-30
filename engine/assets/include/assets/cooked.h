#pragma once
#include <filesystem>

#include "assets/mesh.h"
#include "assets/texture.h"

namespace assets {
// Versioned little-endian data. The reader never falls back to source assets.
inline constexpr uint32_t cooked_version = 3;
inline constexpr auto model_extension    = ".emodel";
inline constexpr auto texture_extension  = ".etex";

bool read_cooked(const std::filesystem::path& file, Model& out, std::string& error,
                 bool materials = true);
bool read_cooked(const std::filesystem::path& file, TextureData& out, std::string& error);
bool write_cooked(const std::filesystem::path& file, const Model& model, std::string& error);
bool write_cooked(const std::filesystem::path& file, const TextureData& texture,
                  std::string& error);
}  // namespace assets
