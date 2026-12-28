#pragma once

// A 2D rasterizer on the CPU: polygons filled antialiased onto an RGBA canvas, with
// gradients, blending, masks and blurs; shapes, strokes and curves as polygons. Written by
// hand, with nothing but the standard library under it: no GPU, no fonts, so it runs in a
// sandbox and in tests. The web engine draws SVG, gradients and <canvas> with it, and the
// SDK's canvas for apps stands on it.

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace fbx::raster {

// Straight (not premultiplied) RGBA.
struct Color {
    uint8_t r = 0, g = 0, b = 0, a = 255;
    [[nodiscard]] bool visible() const noexcept { return a != 0; }
    bool operator==(const Color&) const = default;
};

// The ways of putting a layer over what's behind it (CSS Compositing's blend modes).
enum class BlendMode : uint8_t {
    Normal, Multiply, Screen, Overlay, Darken, Lighten, ColorDodge, ColorBurn, HardLight, SoftLight,
    Difference, Exclusion, Hue, Saturation, Color, Luminosity, PlusLighter
};

// Straight (not premultiplied) RGBA, rows top to bottom.
struct Raster {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba;
    bool tainted = false;   // not to be read back by who drew it (a web page: another site's)
    [[nodiscard]] bool empty() const noexcept { return width == 0 || height == 0; }
};

struct Point {
    float x = 0, y = 0;
};

// x' = a x + c y + e, y' = b x + d y + f, as SVG writes it.
struct Matrix {
    float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    [[nodiscard]] Point apply(Point p) const noexcept { return {a * p.x + c * p.y + e, b * p.x + d * p.y + f}; }
    // This after `first`.
    [[nodiscard]] Matrix after(const Matrix& first) const noexcept;
    [[nodiscard]] std::optional<Matrix> inverse() const noexcept;
    // How much it scales lengths, about.
    [[nodiscard]] float scale() const noexcept;
    static Matrix translate(float x, float y) noexcept { return {1, 0, 0, 1, x, y}; }
    static Matrix scaling(float x, float y) noexcept { return {x, 0, 0, y, 0, 0}; }
};

struct ColorStop {
    float offset = 0;   // 0 to 1, in order
    Color color;
};

// A gradient in its own coordinates, and how they map onto the canvas.
struct GradientPaint {
    enum class Kind { Linear, Radial, Conic } kind = Kind::Linear;
    enum class Spread { Pad, Repeat, Reflect } spread = Spread::Pad;
    float x1 = 0, y1 = 0, x2 = 1, y2 = 0;   // linear: from and to
    float cx = 0, cy = 0, r = 1, fx = 0, fy = 0;   // radial: end circle, and the focus
    float start_angle = 0;   // conic, radians clockwise from up, about (cx, cy)
    std::vector<ColorStop> stops;
    float period_start = 0, period_end = 1;   // what Repeat and Reflect repeat
    Matrix to_canvas;
    // Between two stops, colour and opacity are mixed apart (SVG's gradients and a canvas's)
    // rather than as premultiplied colour (CSS's, where what fades out keeps its colour).
    bool apart = false;
    // The colour at a point in gradient coordinates.
    [[nodiscard]] Color at(Point p) const noexcept;
};

struct Paint {
    Color color;
    std::shared_ptr<const GradientPaint> gradient;   // instead of the colour
    float opacity = 1;
};

using Contours = std::vector<std::vector<Point>>;

// A 2D canvas's globalCompositeOperation, of the Porter-Duff kind (how much of what's drawn
// and of what's there is kept, by each other's alpha).
enum class CompositeOp : uint8_t {
    SourceOver, SourceIn, SourceOut, SourceAtop, DestinationOver, DestinationIn, DestinationOut, DestinationAtop, Xor, Copy
};

// An RGBA canvas that paths and images are composited onto, source over, with a clip.
class Canvas {
public:
    Canvas(uint32_t width, uint32_t height);
    [[nodiscard]] uint32_t width() const noexcept { return width_; }
    [[nodiscard]] uint32_t height() const noexcept { return height_; }

    // Polygons in canvas pixels, filled antialiased by the non-zero or even-odd rule.
    void fill(const Contours& contours, bool even_odd, const Paint& paint);
    void fillRect(float x, float y, float w, float h, Color color, float radius = 0);
    // Stretched over the rectangle, bilinear; `tint` (if any) replaces its colour, keeping alpha.
    void drawRaster(const Raster& image, float x, float y, float w, float h, float opacity = 1, const Color* tint = nullptr);
    // Through a matrix from the image's pixels (0..width, 0..height) to the canvas: rotated,
    // scaled or skewed. Bilinear, with antialiased edges.
    void drawRaster(const Raster& image, const Matrix& to_canvas, float opacity = 1, const Color* tint = nullptr);
    // Another canvas the same size on top of this, faded, and through a coverage mask (if any).
    // Blended with what's here by `blend` (normal: source over).
    void composite(const Canvas& layer, float opacity, const Canvas* mask = nullptr, BlendMode blend = BlendMode::Normal);
    // Another canvas the same size combined with this by a Porter-Duff operator, over all of
    // it (source-in clears what the layer doesn't cover), through a coverage mask (if any).
    void composite(const Canvas& layer, CompositeOp op, const Canvas* mask = nullptr);
    // Coverage of these polygons, as a canvas whose alpha is it: for clip paths.
    static Canvas coverage(uint32_t width, uint32_t height, const Contours& contours, bool even_odd);
    // The same into this one, which has nothing in it (see clear).
    void cover(const Contours& contours, bool even_odd);
    // What's drawn here as a mask, in place: its alpha what it was, or (`luminance`) how light
    // it is; through another mask too (if any, the same size).
    void toMask(bool luminance, const Canvas* through = nullptr);
    // Nothing in it again, and no clip: as new, without its memory being asked for again.
    void clear();
    // A mask from coverage values, one per pixel.
    static Canvas fromAlpha(uint32_t width, uint32_t height, const std::vector<float>& alpha);
    // The rectangle (x0, y0, x1, y1) all its alpha is in, and whether it's all of it there.
    struct Covered {
        std::array<int, 4> box{0, 0, 0, 0};
        bool whole = true;
    };
    [[nodiscard]] Covered covered() const;
    // Pixels set outright (no blending), for a 2D canvas's clearRect and image data;
    // the parts outside the canvas are left out.
    void clearRect(int x, int y, int w, int h);
    [[nodiscard]] Raster readRect(int x, int y, int w, int h) const;
    void writeRect(const Raster& image, int dx, int dy);

    // For SVG filters, each over the whole canvas: blurred about as a Gaussian of these
    // deviations, in pixels (three box blurs each way, as the spec allows); moved by whole
    // pixels; only its alpha kept (SourceAlpha); filled with one colour; and kept only where
    // `by` covers (operator in), or only where it doesn't (out).
    void gaussianBlur(float sx, float sy);
    // How far, in pixels, a blur of that deviation reaches.
    [[nodiscard]] static int blurReach(float deviation);
    // The part of it in (x0, y0)-(x1, y1), which is inside it, as a canvas; and such a part
    // set in its place again (no blending).
    [[nodiscard]] Canvas cropped(const std::array<int, 4>& box) const;
    void put(const Canvas& part, int x, int y);
    void offset(int dx, int dy);
    void alphaOnly();
    void flood(Color color, float opacity);
    // Each colour (not premultiplied; `linear`: in linear light) through a 4x5 matrix, row by row.
    void colorMatrix(const std::array<float, 20>& m, bool linear);
    void keepWhere(const Canvas& by, bool inside);

    void setClip(float x, float y, float w, float h);
    void resetClip();
    [[nodiscard]] Raster toRaster() const;
    // Premultiplied RGBA, 0..1, row by row.
    [[nodiscard]] const std::vector<float>& pixels() const noexcept { return px_; }

private:
    void blendSpan(uint32_t y, uint32_t x0, uint32_t x1, const float* cover, const Paint& paint);
    uint32_t width_, height_;
    std::vector<float> px_;
    // Nothing's outside this (x0, y0, x1, y1), all of it zero: what's put on another canvas,
    // made a mask or cleared is only this much.
    std::array<int, 4> used_{0, 0, 0, 0};
    void use(int x0, int y0, int x1, int y1);
    void useAll() { used_ = {0, 0, static_cast<int>(width_), static_cast<int>(height_)}; }
    int clip_x0_, clip_y0_, clip_x1_, clip_y1_;
};

// Coverage of these polygons (in pixels) alone, 0 to 1 a pixel, row by row: w * h of them.
[[nodiscard]] std::vector<float> coverageOf(int w, int h, const Contours& contours, bool even_odd);
// Rounded corners cut out of an image's alpha (radii in its pixels), antialiased.
void roundCorners(Raster& image, float rx, float ry);
// The image redrawn at this many pixels (bilinear).
[[nodiscard]] Raster resampled(const Raster& image, uint32_t width, uint32_t height);

// Shapes, as polygons.
[[nodiscard]] Contours roundedRect(float x, float y, float w, float h, float rx, float ry);
[[nodiscard]] Contours ellipse(float cx, float cy, float rx, float ry, float scale);
// An ellipse's arc from angle a0 to a1 (radians, clockwise from +x, y down), as points added
// to a polyline, its first and last among them. `scale`: canvas pixels per unit, which
// sets how many; they're pushed out a little so the polygon's area is the arc's.
void appendEllipseArc(std::vector<Point>& line, float cx, float cy, float rx, float ry, float a0, float a1, float scale);
// A polyline's stroke, as polygons to fill non-zero. `closed` joins its end to its start.
struct StrokeStyle {
    float width = 1;
    uint8_t cap = 0;    // butt, round, square
    uint8_t join = 0;   // miter, round, bevel
    float miter_limit = 4;
};
[[nodiscard]] Contours strokeOutline(const std::vector<Point>& line, bool closed, const StrokeStyle& style, float scale);
// Every point through the matrix.
[[nodiscard]] Contours transformed(const Contours& contours, const Matrix& m);

// Curves from a polyline's last point `from` (there already) to `to`, as points added to
// it; `scale` as above. A quadratic and a cubic Bezier, and an arc of an ellipse of radii
// rx, ry turned by `turn` degrees, as SVG's path data gives one (the larger arc or not,
// sweeping clockwise or not; radii too small are grown to reach). Nothing for an arc to
// where it starts; a line when a radius is 0.
void appendQuadratic(std::vector<Point>& line, Point from, Point ctrl, Point to, float scale);
void appendCubic(std::vector<Point>& line, Point from, Point ctrl1, Point ctrl2, Point to, float scale);
void appendArcTo(std::vector<Point>& line, Point from, float rx, float ry, float turn, bool large, bool sweep, Point to, float scale);

}  // namespace fbx::raster
