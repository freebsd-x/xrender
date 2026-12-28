#pragma once

#include "xrender/image_decoder.h"
#include <expected>
#include <system_error>
#include <string>
#include <string_view>
#include <vector>

namespace fbx::xrender {

// The platform's own SVG drawing, for its icons and branding: <rect>, <circle>,
// <ellipse>, <line>, <polyline>, <polygon>, <path> (every command), <g>, transforms,
// solid and linear-gradient fills and strokes with their caps and joins, opacity.
// Drawn by the CPU rasterizer (xrender/raster.h). Not text, images, clipping, masks,
// filters, radial gradients, style sheets: unsupported() names what a drawing asks
// for that is left out. Output is straight (non-premultiplied) RGBA at the requested
// size, the drawing fitted whole and centred.
class SvgEngine {
public:
    static std::expected<ImageData, std::error_code>
    decode(std::string_view svg_data, uint32_t target_w, uint32_t target_h) noexcept;
    // What this drawing uses that decode() doesn't draw ("<text>", "clip-path", ...);
    // empty if it is drawn whole.
    static std::vector<std::string> unsupported(std::string_view svg_data) noexcept;
};

} // namespace fbx::xrender
