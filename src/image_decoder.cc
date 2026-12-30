#include "xrender/image_decoder.h"
#include "xrender/exif_orientation.h"
#include "xrender/svg_engine.h"
#include <png.h>
#include <algorithm>
#include <csetjmp>
#include <iostream>
#include <cstdio>
#include <jpeglib.h>   // (after cstdio: it uses FILE)
#include <fstream>
#include <cstring>
#include <strings.h>
#include <filesystem>
#include <unordered_map>

namespace fbx::xrender {

namespace {
// Memoize decoded images so the same asset at the same size isn't re-decoded —
// and for SVGs re-rasterized at 4x supersampling — every time an ImageElement
// is reconstructed during UI reconciliation (the logo/icon re-decode spam).
// Keyed by path+size, validated by file mtime so an edited asset re-decodes.
// The UI runs single-threaded, so no lock is needed.
struct CachedImage {
    std::filesystem::file_time_type mtime;
    ImageData data;
};
std::unordered_map<std::string, CachedImage> g_decode_cache;
// The text of each drawing read: a sandboxed app can't open it again when the display's
// scale changes and it's to be drawn larger.
std::unordered_map<std::string, std::string> g_svg_text;
std::unordered_map<std::string, std::string> g_kept;       // the other pictures given (keep())
// A bigger one (a photo: a wallpaper, seldom decoded twice) isn't kept.
constexpr std::size_t kCacheableBytes = 16u << 20;

// By its first bytes, whatever the file is called.
bool isSvg(const std::string& path) noexcept {              // (".SVG" too)
    return path.size() > 4 && ::strcasecmp(path.c_str() + path.size() - 4, ".svg") == 0;
}

bool isJpeg(const std::string& path) noexcept {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return false;
    uint8_t b[3]{};
    const bool yes = std::fread(b, 1, 3, fp) == 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF;
    std::fclose(fp);
    return yes;
}

struct JpegError {
    jpeg_error_mgr base;   // first: libjpeg hands back a pointer to it
    jmp_buf jump;
};
void jpegFail(j_common_ptr c) { std::longjmp(reinterpret_cast<JpegError*>(c->err)->jump, 1); }
// A small file can hold thousands of passes over a large picture.
void jpegProgress(j_common_ptr c) {
    if (c->is_decompressor && reinterpret_cast<j_decompress_ptr>(c)->input_scan_number > 200) jpegFail(c);
}

// The pixels into `out`. libjpeg leaves by longjmp when the file is damaged, so
// nothing here may need destroying: what does is the caller's.
bool readJpeg(FILE* fp, ImageData& out, int& orientation) noexcept {
    constexpr uint64_t kMaxPixels = 100'000'000;
    constexpr JDIMENSION kMaxSide = 4096;
    jpeg_decompress_struct c;
    JpegError err;
    jpeg_progress_mgr progress{};
    c.err = jpeg_std_error(&err.base);
    err.base.error_exit = jpegFail;
    err.base.output_message = [](j_common_ptr) {};
    if (setjmp(err.jump)) {
        jpeg_destroy_decompress(&c);
        return false;
    }
    jpeg_create_decompress(&c);
    progress.progress_monitor = jpegProgress;
    c.progress = &progress;
    jpeg_stdio_src(&c, fp);
    jpeg_save_markers(&c, JPEG_APP0 + 1, 0xFFFF);
    (void)jpeg_read_header(&c, TRUE);
    if (uint64_t{c.image_width} * c.image_height > kMaxPixels) jpegFail(reinterpret_cast<j_common_ptr>(&c));
    for (auto m = c.marker_list; m; m = m->next)
        if (m->marker == JPEG_APP0 + 1 && orientation == 1) orientation = exifOrientation(m->data, m->data_length);

    c.out_color_space = JCS_EXT_RGBA;
    c.scale_denom = 8;
    for (c.scale_num = 8;; --c.scale_num) {   // eighths, which the decoding does by itself
        jpeg_calc_output_dimensions(&c);
        if (c.scale_num == 1 || std::max(c.output_width, c.output_height) <= kMaxSide) break;
    }
    if (std::max(c.output_width, c.output_height) > 2 * kMaxSide) jpegFail(reinterpret_cast<j_common_ptr>(&c));

    (void)jpeg_start_decompress(&c);
    out.width_ = c.output_width;
    out.height_ = c.output_height;
    out.pixels_.resize(std::size_t{out.width_} * out.height_ * 4);
    while (c.output_scanline < c.output_height) {
        JSAMPROW row = out.pixels_.data() + std::size_t{c.output_scanline} * out.width_ * 4;
        (void)jpeg_read_scanlines(&c, &row, 1);
    }
    (void)jpeg_finish_decompress(&c);
    jpeg_destroy_decompress(&c);
    return true;
}

// The picture the right way up (EXIF's 2 to 8).
ImageData turned(const ImageData& in, int orientation) {
    const uint32_t w = in.width_, h = in.height_;
    const bool sideways = orientation >= 5;
    ImageData out{std::vector<uint8_t>(in.pixels_.size()), sideways ? h : w, sideways ? w : h};
    for (uint32_t y = 0; y < out.height_; ++y) {
        for (uint32_t x = 0; x < out.width_; ++x) {
            uint32_t sx = x, sy = y;
            switch (orientation) {
                case 2: sx = w - 1 - x;                 break;
                case 3: sx = w - 1 - x; sy = h - 1 - y; break;
                case 4:                 sy = h - 1 - y; break;
                case 5: sx = y;         sy = x;         break;
                case 6: sx = y;         sy = h - 1 - x; break;
                case 7: sx = w - 1 - y; sy = h - 1 - x; break;
                case 8: sx = w - 1 - y; sy = x;         break;
                default: break;
            }
            std::memcpy(&out.pixels_[(std::size_t{y} * out.width_ + x) * 4],
                        &in.pixels_[(std::size_t{sy} * w + sx) * 4], 4);
        }
    }
    return out;
}
} // namespace

void ImageDecoder::keep(const std::string& path, std::string bytes) noexcept {
    if (bytes.empty() || bytes.size() > 1u << 20) return;
    (isSvg(path) ? g_svg_text : g_kept)[path] = std::move(bytes);
}

std::expected<ImageData, std::error_code> ImageDecoder::decode(const std::string& path, uint32_t target_w, uint32_t target_h) noexcept {
    const std::string key = path + '|' + std::to_string(target_w) + 'x' + std::to_string(target_h);

    std::error_code ec;
    auto mtime = std::filesystem::last_write_time(path, ec);
    if (!ec) {
        auto it = g_decode_cache.find(key);
        if (it != g_decode_cache.end() && it->second.mtime == mtime) {
            return it->second.data;   // copy of cached pixels — no re-decode
        }
    }

    auto res = (isSvg(path)) ? decodeSvg(path, target_w, target_h)
             : isJpeg(path)              ? decodeJpeg(path)
                                         : decodePng(path);
    if (!res)
        if (const auto kept = g_kept.find(path); kept != g_kept.end()) return decodeBytes(kept->second);
    if (res && !ec && res->pixels_.size() <= kCacheableBytes) {
        g_decode_cache[key] = CachedImage{mtime, res.value()};
    }
    return res;
}

namespace {
// A PNG's pixels, from an open file (closed by the caller).
std::expected<ImageData, std::error_code> pngFrom(FILE* fp) noexcept {
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!png) return std::unexpected(std::make_error_code(std::errc::not_enough_memory));

    png_infop info = png_create_info_struct(png);
    if (!info) {
        png_destroy_read_struct(&png, nullptr, nullptr);
        return std::unexpected(std::make_error_code(std::errc::not_enough_memory));
    }

    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, nullptr);
        return std::unexpected(std::make_error_code(std::errc::io_error));
    }

    png_init_io(png, fp);
    png_read_info(png, info);

    int width = png_get_image_width(png, info);
    int height = png_get_image_height(png, info);
    // (A small file can say it's a huge picture: as for a JPEG.)
    if (width <= 0 || height <= 0 || uint64_t(width) * uint64_t(height) > 100'000'000u) {
        png_destroy_read_struct(&png, &info, nullptr);
        return std::unexpected(std::make_error_code(std::errc::file_too_large));
    }
    png_byte color_type = png_get_color_type(png, info);
    png_byte bit_depth = png_get_bit_depth(png, info);

    if (bit_depth == 16) png_set_strip_16(png);
    if (color_type == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (color_type == PNG_COLOR_TYPE_RGB || color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_PALETTE) {
        png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    }
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA) {
        png_set_gray_to_rgb(png);
    }

    png_read_update_info(png, info);

    std::vector<png_bytep> row_pointers(height);
    std::vector<uint8_t> pixels(width * height * 4);

    for (int y = 0; y < height; y++) {
        row_pointers[y] = pixels.data() + y * width * 4;
    }

    png_read_image(png, row_pointers.data());

    png_destroy_read_struct(&png, &info, nullptr);

    return ImageData{
        .pixels_ = std::move(pixels),
        .width_ = static_cast<uint32_t>(width),
        .height_ = static_cast<uint32_t>(height)
    };
}
}  // namespace

std::expected<ImageData, std::error_code> ImageDecoder::decodePng(const std::string& path) noexcept {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return std::unexpected(std::make_error_code(std::errc::no_such_file_or_directory));
    auto img = pngFrom(fp);
    std::fclose(fp);
    if (img) std::cout << "[xrender] Decoded PNG: " << path << " (" << img->width_ << "x" << img->height_ << ")\n";
    return img;
}

std::expected<ImageData, std::error_code> ImageDecoder::decodeBytes(const std::string& bytes) noexcept {
    if (bytes.size() < 8) return std::unexpected(std::make_error_code(std::errc::invalid_argument));
    FILE* fp = ::fmemopen(const_cast<char*>(bytes.data()), bytes.size(), "rb");
    if (!fp) return std::unexpected(std::make_error_code(std::errc::not_enough_memory));
    const auto u = [&](size_t i) { return static_cast<unsigned char>(bytes[i]); };
    std::expected<ImageData, std::error_code> out = std::unexpected(std::make_error_code(std::errc::invalid_argument));
    if (u(0) == 0xFF && u(1) == 0xD8 && u(2) == 0xFF) {
        ImageData img{};
        int orientation = 1;
        if (readJpeg(fp, img, orientation)) out = orientation != 1 ? turned(img, orientation) : std::move(img);
        else out = std::unexpected(std::make_error_code(std::errc::io_error));
    } else if (u(0) == 0x89 && bytes.compare(1, 3, "PNG") == 0) {
        out = pngFrom(fp);
    }
    std::fclose(fp);
    return out;
}

std::expected<ImageData, std::error_code> ImageDecoder::decodeJpeg(const std::string& path) noexcept {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return std::unexpected(std::make_error_code(std::errc::no_such_file_or_directory));
    ImageData img{};
    int orientation = 1;
    const bool ok = readJpeg(fp, img, orientation);
    std::fclose(fp);
    if (!ok) return std::unexpected(std::make_error_code(std::errc::io_error));
    if (orientation != 1) img = turned(img, orientation);
    std::cout << "[xrender] Decoded JPEG: " << path << " (" << img.width_ << "x" << img.height_ << ")\n";
    return img;
}

std::expected<ImageData, std::error_code> ImageDecoder::decodeSvg(const std::string& path, uint32_t target_w, uint32_t target_h) noexcept {
    std::ifstream file(path);
    if (!file.is_open()) {
        if (const auto read = g_svg_text.find(path); read != g_svg_text.end())
            return SvgEngine::decode(read->second, target_w, target_h);
        return std::unexpected(std::make_error_code(std::errc::no_such_file_or_directory));
    }

    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::cout << "[xrender] Loading custom SvgEngine for: " << path << "\n";
    auto drawn = SvgEngine::decode(content, target_w, target_h);
    if (drawn && content.size() <= 1u << 20) g_svg_text[path] = std::move(content);
    return drawn;
}

} // namespace fbx::xrender
