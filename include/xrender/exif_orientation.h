#pragma once

// How a camera held the picture: the orientation in a JPEG's EXIF data. Phones
// save the sensor's rows as they come and say here how to turn them.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace fbx::xrender {

// An APP1 marker's contents → 1 (as it is) to 8; 1 if it doesn't say, or is
// damaged. Every offset in it is checked: the file can say anything.
inline int exifOrientation(const uint8_t* d, std::size_t n) noexcept {
    if (!d || n < 14 || std::memcmp(d, "Exif\0\0", 6) != 0) return 1;
    d += 6; n -= 6;                       // offsets count from the TIFF header
    const bool little = d[0] == 'I' && d[1] == 'I';
    if (!little && !(d[0] == 'M' && d[1] == 'M')) return 1;
    const auto u16 = [&](std::size_t at) -> uint32_t {
        return little ? d[at] | d[at + 1] << 8 : d[at] << 8 | d[at + 1];
    };
    const auto u32 = [&](std::size_t at) -> uint32_t {
        return little ? u16(at) | u16(at + 2) << 16 : u16(at) << 16 | u16(at + 2);
    };
    if (u16(2) != 42) return 1;
    const std::size_t ifd = u32(4);
    if (ifd > n - 2) return 1;            // (n >= 8 here)
    const uint32_t count = u16(ifd);
    for (uint32_t i = 0; i < count; ++i) {
        const std::size_t at = ifd + 2 + std::size_t{i} * 12;
        if (at + 12 > n) return 1;
        if (u16(at) != 0x0112) continue;
        const uint32_t v = u16(at + 8);   // a SHORT, kept in the entry itself
        return u16(at + 2) == 3 && v >= 1 && v <= 8 ? static_cast<int>(v) : 1;
    }
    return 1;
}

}  // namespace fbx::xrender
