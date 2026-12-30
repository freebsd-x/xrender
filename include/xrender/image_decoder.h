#pragma once

#include <string>
#include <vector>
#include <expected>
#include <system_error>
#include <cstdint>

namespace fbx::xrender {

struct ImageData {
    std::vector<uint8_t> pixels_; // RGBA 8-bit per channel
    uint32_t width_;
    uint32_t height_;
};

class ImageDecoder {
public:
    static std::expected<ImageData, std::error_code> decode(const std::string& path, uint32_t target_w = 64, uint32_t target_h = 64) noexcept;
    // A picture's file, read by the caller: decode() uses it when the path can't be opened, as in a sandbox.
    static void keep(const std::string& path, std::string bytes) noexcept;
    static std::expected<ImageData, std::error_code> decodePng(const std::string& path) noexcept;
    // A PNG or a JPEG already read (one the caller may open and another process may not):
    // by its first bytes.
    static std::expected<ImageData, std::error_code> decodeBytes(const std::string& bytes) noexcept;
    // Turned as its camera was held (EXIF). One over 4096 pixels a side comes
    // out smaller; one over 100 megapixels is refused.
    static std::expected<ImageData, std::error_code> decodeJpeg(const std::string& path) noexcept;
    static std::expected<ImageData, std::error_code> decodeSvg(const std::string& path, uint32_t target_w, uint32_t target_h) noexcept;
};

} // namespace fbx::xrender
