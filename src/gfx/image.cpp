#include "gfx/image.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

#include <png.h>

namespace hound::gfx {

namespace {

// RAII wrapper around a FILE* so the file is closed even on error.
struct FileCloser {
    void operator()(FILE* f) const { if (f) std::fclose(f); }
};
using FilePtr = std::unique_ptr<FILE, FileCloser>;

// libpng error handler that longjmps instead of aborting, so callers can
// recover from corrupt PNGs without terminating the process.
struct PngErrorContext {
    jmp_buf jmpbuf;
};

void png_error_handler(png_structp png, png_const_charp msg) {
    auto* ctx = static_cast<PngErrorContext*>(png_get_error_ptr(png));
    std::cerr << "PNG ERROR in load_image: " << (msg?msg:"null") << "\n";
    longjmp(ctx->jmpbuf, 1);
}

void png_warning_handler(png_structp, png_const_charp) {
    // Ignore warnings (e.g. ancillary chunk issues).
}

// Read raw pixel rows from a fully decoded RGBA image into `out`.
void read_rgba_rows(png_structp png, png_infop info, std::vector<std::uint8_t>& out) {
    const int width = png_get_image_width(png, info);
    const int height = png_get_image_height(png, info);
    const int row_bytes = png_get_rowbytes(png, info);

    out.assign(static_cast<std::size_t>(height) * row_bytes, 0);

    std::vector<png_bytep> row_pointers(height);
    for (int y = 0; y < height; ++y) {
        row_pointers[y] = &out[static_cast<std::size_t>(y) * row_bytes];
    }
    png_read_image(png, row_pointers.data());
}

// Expand palette/gray/low-bit-depth images to RGBA8 before reading.
void prepare_rgba(png_structp png, png_infop info) {
    int color_type = png_get_color_type(png, info);
    int bit_depth = png_get_bit_depth(png, info);

    // Palette -> RGB.
    if (color_type == PNG_COLOR_TYPE_PALETTE)
        png_set_palette_to_rgb(png);
    // Low bit depth -> 8 bit.
    if (bit_depth < 8)
        png_set_packing(png);
    // Gray -> RGB.
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png);
    // 16 bit -> 8 bit.
    if (bit_depth == 16)
        png_set_scale_16(png);
    // No alpha channel -> add opaque alpha (RGB -> RGBA).
    if ((color_type & PNG_COLOR_MASK_ALPHA) == 0)
        png_set_add_alpha(png, 0xFF, PNG_FILLER_AFTER);

    // Apply all transforms once.
    png_read_update_info(png, info);
}

} // namespace

std::optional<Image> load_image(const std::string& path) {
    Image img;

    FilePtr fp(std::fopen(path.c_str(), "rb"));
    if (!fp) return std::nullopt;

    // Verify PNG signature.
    png_byte sig[8];
    if (std::fread(sig, 1, 8, fp.get()) != 8 || png_sig_cmp(sig, 0, 8) != 0)
        return std::nullopt;

    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!png) return std::nullopt;

    png_infop info = png_create_info_struct(png);
    if (!info) {
        png_destroy_read_struct(&png, nullptr, nullptr);
        return std::nullopt;
    }

    PngErrorContext err_ctx;
    if (setjmp(err_ctx.jmpbuf) != 0) {
        png_destroy_read_struct(&png, &info, nullptr);
        return std::nullopt;
    }
    png_set_error_fn(png, &err_ctx, png_error_handler, png_warning_handler);

    // Hand the file to libpng. The file pointer is already positioned right
    // after the 8-byte signature we read above; tell libpng those 8 bytes have
    // already been consumed so it starts reading the IHDR chunk next.
    png_init_io(png, fp.get());
    png_set_sig_bytes(png, 8);

    png_read_info(png, info);
    prepare_rgba(png, info);

    img.width = png_get_image_width(png, info);
    img.height = png_get_image_height(png, info);
    if (img.width <= 0 || img.height <= 0) {
        png_destroy_read_struct(&png, &info, nullptr);
        return std::nullopt;
    }

    read_rgba_rows(png, info, img.rgba);
    img.loaded = true;

    png_destroy_read_struct(&png, &info, nullptr);
    return img;
}

} // namespace hound::gfx
