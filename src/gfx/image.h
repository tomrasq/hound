#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace hound::gfx {

// Decoded image: RGBA pixels, row-major, top row first.
struct Image {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;  // size = width * height * 4
    bool loaded = false;
};

// Load a PNG image from a file path. Returns nullopt if the file cannot be
// read or decoded. Only PNG is supported for now (libpng is already a linked
// dependency of the project).
std::optional<Image> load_image(const std::string& path);

} // namespace hound::gfx
