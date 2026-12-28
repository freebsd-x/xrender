// The CPU rasterizer under the web engine and the SDK's canvas: polygons filled by scanline with
// eight sub-rows per pixel and exact coverage along each, then composited source over.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <functional>

#include "xrender/raster.h"

namespace fbx::raster {

namespace {

constexpr int kSubRows = 8;
constexpr float kPi = 3.14159265358979f;
constexpr size_t kMaxEdges = 2'000'000;   // one fill's polygons, past which the rest are dropped

bool finite(Point p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::fabs(p.x) < 1e7f && std::fabs(p.y) < 1e7f; }

struct Premul {
    float r = 0, g = 0, b = 0, a = 0;
};

Premul premul(Color c, float opacity) {
    const float a = static_cast<float>(c.a) / 255.0f * opacity;
    return {static_cast<float>(c.r) / 255.0f * a, static_cast<float>(c.g) / 255.0f * a, static_cast<float>(c.b) / 255.0f * a, a};
}

// A coordinate as an int, whatever it was: NaN and the huge are clamped first.
int toInt(float v) {
    if (!(v > -1e8f)) return -100'000'000;
    if (!(v < 1e8f)) return 100'000'000;
    return static_cast<int>(v);
}

// toInt(std::floor(v)), without the call that is on a plain x86-64 (one or two a pixel).
int floorInt(float v) {
    const int t = toInt(v);
    return t - (static_cast<float>(t) > v ? 1 : 0);
}

uint8_t toByte(float v) { return static_cast<uint8_t>(std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f)); }

}  // namespace

// ── Matrices ─────────────────────────────────────────────────────────────────

Matrix Matrix::after(const Matrix& m) const noexcept {
    return {a * m.a + c * m.b, b * m.a + d * m.b, a * m.c + c * m.d, b * m.c + d * m.d, a * m.e + c * m.f + e, b * m.e + d * m.f + f};
}

std::optional<Matrix> Matrix::inverse() const noexcept {
    const float det = a * d - b * c;
    if (!std::isfinite(det) || std::fabs(det) < 1e-12f) return std::nullopt;
    const float inv = 1.0f / det;
    Matrix r;
    r.a = d * inv;
    r.b = -b * inv;
    r.c = -c * inv;
    r.d = a * inv;
    r.e = (c * f - d * e) * inv;
    r.f = (b * e - a * f) * inv;
    return r;
}

float Matrix::scale() const noexcept {
    const float s = std::sqrt(std::fabs(a * d - b * c));
    return std::isfinite(s) ? s : 1.0f;
}

// ── Gradients ────────────────────────────────────────────────────────────────

Color GradientPaint::at(Point p) const noexcept {
    if (stops.empty()) return {0, 0, 0, 0};
    float t = 0;
    if (kind == Kind::Linear) {
        const float dx = x2 - x1, dy = y2 - y1;
        const float len2 = dx * dx + dy * dy;
        if (len2 <= 1e-12f) return stops.back().color;
        t = ((p.x - x1) * dx + (p.y - y1) * dy) / len2;
    } else if (kind == Kind::Radial) {
        // Two-point conical, as SVG's focus makes it: p is on the circle centred at
        // f + t (c - f) with radius t r.
        const float cdx = cx - fx, cdy = cy - fy, pdx = p.x - fx, pdy = p.y - fy;
        const float qa = cdx * cdx + cdy * cdy - r * r;
        const float qb = pdx * cdx + pdy * cdy;
        const float qc = pdx * pdx + pdy * pdy;
        if (std::fabs(qa) < 1e-9f) {
            if (std::fabs(qb) < 1e-12f) return stops.back().color;
            t = qc / (2 * qb);
        } else {
            const float disc = qb * qb - qa * qc;
            if (disc < 0) return {0, 0, 0, 0};
            const float root = std::sqrt(disc);
            const float t1 = (qb + root) / qa, t2 = (qb - root) / qa;
            t = std::max(t1, t2);
            if (t * r < 0) t = std::min(t1, t2);
        }
    } else {
        float angle = std::atan2(p.x - cx, -(p.y - cy)) - start_angle;
        t = angle / (2 * kPi);
        t -= std::floor(t);
    }
    if (!std::isfinite(t)) return stops.back().color;
    if (spread != Spread::Pad) {
        const float period = period_end - period_start;
        if (period <= 1e-6f) return stops.back().color;
        float u = (t - period_start) / period;
        if (spread == Spread::Repeat) {
            u -= std::floor(u);
        } else {
            u = std::fmod(std::fabs(u), 2.0f);
            if (u > 1) u = 2 - u;
        }
        t = period_start + u * period;
    }
    if (t <= stops.front().offset) return stops.front().color;
    if (t >= stops.back().offset) return stops.back().color;
    size_t i = 1;
    while (i < stops.size() && stops[i].offset < t) ++i;
    if (i >= stops.size()) return stops.back().color;
    const ColorStop& s0 = stops[i - 1];
    const ColorStop& s1 = stops[i];
    const float span = s1.offset - s0.offset;
    const float f = span <= 1e-9f ? 1.0f : (t - s0.offset) / span;
    if (apart) {
        const auto mix = [f](uint8_t from, uint8_t to) {
            return static_cast<uint8_t>(std::lround(from + (static_cast<float>(to) - static_cast<float>(from)) * f));
        };
        return {mix(s0.color.r, s1.color.r), mix(s0.color.g, s1.color.g), mix(s0.color.b, s1.color.b), mix(s0.color.a, s1.color.a)};
    }
    // In premultiplied colour, as CSS does it.
    const Premul a = premul(s0.color, 1), b = premul(s1.color, 1);
    const float ra = a.r + (b.r - a.r) * f, ga = a.g + (b.g - a.g) * f, ba = a.b + (b.b - a.b) * f, aa = a.a + (b.a - a.a) * f;
    if (aa <= 0) return {0, 0, 0, 0};
    return {toByte(ra / aa), toByte(ga / aa), toByte(ba / aa), toByte(aa)};
}

// ── The canvas ───────────────────────────────────────────────────────────────

Canvas::Canvas(uint32_t width, uint32_t height)
    : width_(width), height_(height), px_(static_cast<size_t>(width) * height * 4, 0.0f) {
    resetClip();
}

void Canvas::use(int x0, int y0, int x1, int y1) {
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, static_cast<int>(width_));
    y1 = std::min(y1, static_cast<int>(height_));
    if (x1 <= x0 || y1 <= y0) return;
    if (used_[2] <= used_[0]) used_ = {x0, y0, x1, y1};
    else used_ = {std::min(used_[0], x0), std::min(used_[1], y0), std::max(used_[2], x1), std::max(used_[3], y1)};
}

void Canvas::setClip(float x, float y, float w, float h) {
    clip_x0_ = std::clamp(floorInt(x), 0, static_cast<int>(width_));
    clip_y0_ = std::clamp(floorInt(y), 0, static_cast<int>(height_));
    clip_x1_ = std::clamp(toInt(std::ceil(x + w)), clip_x0_, static_cast<int>(width_));
    clip_y1_ = std::clamp(toInt(std::ceil(y + h)), clip_y0_, static_cast<int>(height_));
}

void Canvas::resetClip() {
    clip_x0_ = 0;
    clip_y0_ = 0;
    clip_x1_ = static_cast<int>(width_);
    clip_y1_ = static_cast<int>(height_);
}

void Canvas::blendSpan(uint32_t y, uint32_t x0, uint32_t x1, const float* cover, const Paint& paint) {
    use(static_cast<int>(x0), static_cast<int>(y), static_cast<int>(x1), static_cast<int>(y) + 1);
    const Premul solid = premul(paint.color, paint.opacity);
    std::optional<Matrix> inv;
    if (paint.gradient) inv = paint.gradient->to_canvas.inverse();
    float* row = px_.data() + static_cast<size_t>(y) * width_ * 4;
    for (uint32_t x = x0; x < x1; ++x) {
        const float c = std::min(1.0f, std::fabs(cover[x]));
        if (c <= 0.0005f) continue;
        Premul src = solid;
        if (paint.gradient) {
            if (!inv) continue;
            const Point g = inv->apply({static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f});
            src = premul(paint.gradient->at(g), paint.opacity);
        }
        float* d = row + static_cast<size_t>(x) * 4;
        const float sa = src.a * c;
        d[0] = src.r * c + d[0] * (1 - sa);
        d[1] = src.g * c + d[1] * (1 - sa);
        d[2] = src.b * c + d[2] * (1 - sa);
        d[3] = sa + d[3] * (1 - sa);
    }
}

namespace {

struct Edge {
    float x0, y0, x1, y1;
    int dir;
};

// Coverage of polygons, row by row, into `out(y, cover, x0, x1)`.
template <typename Out>
void scan(const Contours& contours, bool even_odd, int cx0, int cy0, int cx1, int cy1, Out out) {
    if (cx1 <= cx0 || cy1 <= cy0) return;
    std::vector<Edge> edges;
    float min_y = 1e30f, max_y = -1e30f, min_x = 1e30f, max_x = -1e30f;
    for (const auto& c : contours) {
        if (c.size() < 2) continue;
        for (size_t i = 0; i < c.size() && edges.size() < kMaxEdges; ++i) {
            Point a = c[i], b = c[(i + 1) % c.size()];
            if (!finite(a) || !finite(b) || a.y == b.y) continue;
            int dir = 1;
            if (a.y > b.y) {
                std::swap(a, b);
                dir = -1;
            }
            edges.push_back({a.x, a.y, b.x, b.y, dir});
            min_y = std::min(min_y, a.y);
            max_y = std::max(max_y, b.y);
            min_x = std::min({min_x, a.x, b.x});
            max_x = std::max({max_x, a.x, b.x});
        }
    }
    if (edges.empty()) return;
    const int y_start = std::max(cy0, static_cast<int>(std::floor(min_y)));
    const int y_end = std::min(cy1, static_cast<int>(std::ceil(max_y)));
    const int x_start = std::max(cx0, static_cast<int>(std::floor(min_x)));
    const int x_end = std::min(cx1, static_cast<int>(std::ceil(max_x)) + 1);
    if (y_start >= y_end || x_start >= x_end) return;
    std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) { return a.y0 < b.y0; });

    const size_t w = static_cast<size_t>(cx1);
    std::vector<float> cover(w + 2, 0.0f), run(w + 2, 0.0f);
    std::vector<const Edge*> active;
    std::vector<std::pair<float, int>> xs;
    size_t next = 0;
    constexpr float kWeight = 1.0f / kSubRows;
    for (int y = y_start; y < y_end; ++y) {
        // Edges reaching this row come in, those finished before it go.
        while (next < edges.size() && edges[next].y0 < static_cast<float>(y + 1)) active.push_back(&edges[next++]);
        active.erase(std::remove_if(active.begin(), active.end(), [y](const Edge* e) { return e->y1 <= static_cast<float>(y); }), active.end());
        if (active.empty()) continue;
        std::fill(cover.begin() + x_start, cover.begin() + x_end + 1, 0.0f);
        std::fill(run.begin() + x_start, run.begin() + x_end + 1, 0.0f);
        bool any = false;
        for (int s = 0; s < kSubRows; ++s) {
            const float sy = static_cast<float>(y) + (static_cast<float>(s) + 0.5f) / kSubRows;
            xs.clear();
            for (const Edge* e : active) {
                if (sy < e->y0 || sy >= e->y1) continue;
                const float x = e->x0 + (sy - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0);
                xs.emplace_back(x, e->dir);
            }
            if (xs.size() < 2) continue;
            std::sort(xs.begin(), xs.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            int winding = 0;
            for (size_t k = 0; k + 1 < xs.size(); ++k) {
                winding += even_odd ? 1 : xs[k].second;
                const bool inside = even_odd ? (winding & 1) != 0 : winding != 0;
                if (!inside) continue;
                float xa = std::max(xs[k].first, static_cast<float>(x_start));
                float xb = std::min(xs[k + 1].first, static_cast<float>(x_end));
                if (xa >= xb) continue;
                any = true;
                const int ia = static_cast<int>(std::floor(xa)), ib = static_cast<int>(std::floor(xb));
                if (ia == ib) {
                    cover[ia] += (xb - xa) * kWeight;
                } else {
                    cover[ia] += (static_cast<float>(ia + 1) - xa) * kWeight;
                    run[ia + 1] += kWeight;
                    run[ib] -= kWeight;
                    if (ib < x_end) cover[ib] += (xb - static_cast<float>(ib)) * kWeight;
                }
            }
        }
        if (!any) continue;
        float acc = 0;
        for (int x = x_start; x < x_end; ++x) {
            acc += run[x];
            cover[x] += acc;
        }
        out(y, cover.data(), x_start, x_end);
    }
}

}  // namespace

void Canvas::fill(const Contours& contours, bool even_odd, const Paint& paint) {
    scan(contours, even_odd, clip_x0_, clip_y0_, clip_x1_, clip_y1_, [&](int y, const float* cover, int x0, int x1) {
        blendSpan(static_cast<uint32_t>(y), static_cast<uint32_t>(x0), static_cast<uint32_t>(x1), cover, paint);
    });
}

Canvas Canvas::fromAlpha(uint32_t width, uint32_t height, const std::vector<float>& alpha) {
    Canvas out(width, height);
    out.useAll();
    for (size_t i = 0; i < alpha.size() && i * 4 + 3 < out.px_.size(); ++i) out.px_[i * 4 + 3] = alpha[i];
    return out;
}

Canvas Canvas::coverage(uint32_t width, uint32_t height, const Contours& contours, bool even_odd) {
    Canvas out(width, height);
    out.cover(contours, even_odd);
    return out;
}

void Canvas::cover(const Contours& contours, bool even_odd) {
    scan(contours, even_odd, 0, 0, static_cast<int>(width_), static_cast<int>(height_), [&](int y, const float* cover, int x0, int x1) {
        use(x0, y, x1, y + 1);
        float* row = px_.data() + static_cast<size_t>(y) * width_ * 4;
        for (int x = x0; x < x1; ++x) row[static_cast<size_t>(x) * 4 + 3] = std::min(1.0f, std::fabs(cover[x]));
    });
}

void Canvas::toMask(bool luminance, const Canvas* through) {
    if (through && (through->width_ != width_ || through->height_ != height_)) through = nullptr;
    for (int y = used_[1]; y < used_[3]; ++y)
        for (int x = used_[0]; x < used_[2]; ++x) {
            const size_t i = (static_cast<size_t>(y) * width_ + static_cast<size_t>(x)) * 4;
            float k = luminance ? 0.2126f * px_[i] + 0.7152f * px_[i + 1] + 0.0722f * px_[i + 2] : px_[i + 3];
            if (through) k *= through->px_[i + 3];
            px_[i] = px_[i + 1] = px_[i + 2] = 0;
            px_[i + 3] = k;
        }
}

void Canvas::clear() {
    for (int y = used_[1]; y < used_[3]; ++y)
        std::memset(&px_[(static_cast<size_t>(y) * width_ + static_cast<size_t>(used_[0])) * 4], 0, static_cast<size_t>(used_[2] - used_[0]) * 4 * sizeof(float));
    used_ = {0, 0, 0, 0};
    resetClip();
}

std::vector<float> coverageOf(int w, int h, const Contours& contours, bool even_odd) {
    std::vector<float> out(static_cast<size_t>(w) * h, 0.0f);
    scan(contours, even_odd, 0, 0, w, h, [&](int y, const float* cover, int x0, int x1) {
        for (int x = x0; x < x1; ++x) out[static_cast<size_t>(y) * w + x] = std::min(1.0f, std::fabs(cover[x]));
    });
    return out;
}

void Canvas::fillRect(float x, float y, float w, float h, Color color, float radius) {
    if (w <= 0 || h <= 0) return;
    Paint p;
    p.color = color;
    fill(roundedRect(x, y, w, h, radius, radius), false, p);
}

void Canvas::drawRaster(const Raster& image, float x, float y, float w, float h, float opacity, const Color* tint) {
    if (image.empty() || w <= 0 || h <= 0 || !std::isfinite(x) || !std::isfinite(y)) return;
    const int x0 = std::max(clip_x0_, floorInt(x));
    const int y0 = std::max(clip_y0_, floorInt(y));
    const int x1 = std::min(clip_x1_, toInt(std::ceil(x + w)));
    const int y1 = std::min(clip_y1_, toInt(std::ceil(y + h)));
    use(x0, y0, x1, y1);
    const float sx = static_cast<float>(image.width) / w, sy = static_cast<float>(image.height) / h;
    const auto texel = [&](int tx, int ty) {
        tx = std::clamp(tx, 0, static_cast<int>(image.width) - 1);
        ty = std::clamp(ty, 0, static_cast<int>(image.height) - 1);
        const uint8_t* p = image.rgba.data() + (static_cast<size_t>(ty) * image.width + static_cast<size_t>(tx)) * 4;
        const float a = p[3] / 255.0f;
        if (tint) return Premul{tint->r / 255.0f * a, tint->g / 255.0f * a, tint->b / 255.0f * a, a};
        return Premul{p[0] / 255.0f * a, p[1] / 255.0f * a, p[2] / 255.0f * a, a};
    };
    const float tint_alpha = tint ? tint->a / 255.0f : 1.0f;
    for (int py = y0; py < y1; ++py) {
        const float cov_y = std::min(static_cast<float>(py + 1), y + h) - std::max(static_cast<float>(py), y);
        if (cov_y <= 0) continue;
        const float v = (static_cast<float>(py) + 0.5f - y) * sy - 0.5f;
        const int ty = floorInt(v);
        const float fy = v - static_cast<float>(ty);
        float* row = px_.data() + static_cast<size_t>(py) * width_ * 4;
        for (int px = x0; px < x1; ++px) {
            const float cov_x = std::min(static_cast<float>(px + 1), x + w) - std::max(static_cast<float>(px), x);
            if (cov_x <= 0) continue;
            const float u = (static_cast<float>(px) + 0.5f - x) * sx - 0.5f;
            const int tx = floorInt(u);
            const float fx = u - static_cast<float>(tx);
            const Premul a = texel(tx, ty), b = texel(tx + 1, ty), c = texel(tx, ty + 1), d = texel(tx + 1, ty + 1);
            const auto mix = [&](float pa, float pb, float pc, float pd) {
                return (pa * (1 - fx) + pb * fx) * (1 - fy) + (pc * (1 - fx) + pd * fx) * fy;
            };
            const float k = std::min(1.0f, cov_x) * std::min(1.0f, cov_y) * opacity * tint_alpha;
            const float sr = mix(a.r, b.r, c.r, d.r) * k, sg = mix(a.g, b.g, c.g, d.g) * k, sb = mix(a.b, b.b, c.b, d.b) * k,
                        sa = mix(a.a, b.a, c.a, d.a) * k;
            float* o = row + static_cast<size_t>(px) * 4;
            o[0] = sr + o[0] * (1 - sa);
            o[1] = sg + o[1] * (1 - sa);
            o[2] = sb + o[2] * (1 - sa);
            o[3] = sa + o[3] * (1 - sa);
        }
    }
}

void Canvas::drawRaster(const Raster& image, const Matrix& to_canvas, float opacity, const Color* tint) {
    if (image.empty() || opacity <= 0 || (tint && tint->a == 0)) return;
    const auto inv = to_canvas.inverse();
    if (!inv) return;
    const float iw = static_cast<float>(image.width), ih = static_cast<float>(image.height);
    float minx = INFINITY, miny = INFINITY, maxx = -INFINITY, maxy = -INFINITY;
    for (const Point p : {Point{0, 0}, Point{iw, 0}, Point{0, ih}, Point{iw, ih}}) {
        const Point q = to_canvas.apply(p);
        if (!std::isfinite(q.x) || !std::isfinite(q.y)) return;
        minx = std::min(minx, q.x);
        miny = std::min(miny, q.y);
        maxx = std::max(maxx, q.x);
        maxy = std::max(maxy, q.y);
    }
    const int x0 = std::max(clip_x0_, floorInt(minx)), x1 = std::min(clip_x1_, toInt(std::ceil(maxx)));
    const int y0 = std::max(clip_y0_, floorInt(miny)), y1 = std::min(clip_y1_, toInt(std::ceil(maxy)));
    use(x0, y0, x1, y1);
    // Pixel for pixel (a canvas drawing an image at its own size): each as it is.
    if (!tint && to_canvas.a == 1 && to_canvas.b == 0 && to_canvas.c == 0 && to_canvas.d == 1 && std::abs(to_canvas.e) < 1e6f &&
        std::abs(to_canvas.f) < 1e6f && to_canvas.e == std::floor(to_canvas.e) && to_canvas.f == std::floor(to_canvas.f) &&
        iw < 1e6f && ih < 1e6f) {
        const int ox = static_cast<int>(to_canvas.e), oy = static_cast<int>(to_canvas.f);
        for (int py = y0; py < y1; ++py) {
            const uint8_t* p = image.rgba.data() + (static_cast<size_t>(py - oy) * image.width + static_cast<size_t>(x0 - ox)) * 4;
            float* o = px_.data() + (static_cast<size_t>(py) * width_ + static_cast<size_t>(x0)) * 4;
            for (int px = x0; px < x1; ++px, p += 4, o += 4) {
                const float a = p[3] / 255.0f, sa = a * opacity;
                o[0] = p[0] / 255.0f * a * opacity + o[0] * (1 - sa);
                o[1] = p[1] / 255.0f * a * opacity + o[1] * (1 - sa);
                o[2] = p[2] / 255.0f * a * opacity + o[2] * (1 - sa);
                o[3] = sa + o[3] * (1 - sa);
            }
        }
        return;
    }
    // How many image pixels one canvas pixel spans along each image axis: for the edges.
    // (u = a x + c y + e: its gradient is (a, c).)
    const float su = std::max(std::hypot(inv->a, inv->c), 1e-6f), sv = std::max(std::hypot(inv->b, inv->d), 1e-6f);
    // A pixel's four numbers at once.
    using Four = float __attribute__((vector_size(16)));
    using Bytes = uint8_t __attribute__((vector_size(4)));
    const int w = static_cast<int>(image.width), h = static_cast<int>(image.height);
    const auto at = [&](int tx, int ty) {
        return image.rgba.data() + (static_cast<size_t>(std::clamp(ty, 0, h - 1)) * image.width + static_cast<size_t>(std::clamp(tx, 0, w - 1))) * 4;
    };
    const Four tinted = tint ? Four{tint->r / 255.0f, tint->g / 255.0f, tint->b / 255.0f, 1} : Four{};
    const auto texel = [&](const uint8_t* p) {
        Bytes bytes;
        std::memcpy(&bytes, p, 4);
        const Four straight = __builtin_convertvector(bytes, Four) / 255.0f;
        const float a = straight[3];
        return tint ? tinted * a : straight * Four{a, a, a, 1};
    };
    const float tint_alpha = tint ? tint->a / 255.0f : 1.0f;
    for (int py = y0; py < y1; ++py) {
        float* row = px_.data() + static_cast<size_t>(py) * width_ * 4;
        for (int px = x0; px < x1; ++px) {
            const Point uv = inv->apply({static_cast<float>(px) + 0.5f, static_cast<float>(py) + 0.5f});
            // Coverage of this pixel by the image's quad, from its distance to the edges.
            const float cu = std::clamp(std::min(uv.x, iw - uv.x) / su + 0.5f, 0.0f, 1.0f);
            const float cv = std::clamp(std::min(uv.y, ih - uv.y) / sv + 0.5f, 0.0f, 1.0f);
            if (cu <= 0 || cv <= 0) continue;
            const float u = uv.x - 0.5f, v = uv.y - 0.5f;
            const int tx = floorInt(u), ty = floorInt(v);
            const uint8_t *a = at(tx, ty), *b = at(tx + 1, ty), *c = at(tx, ty + 1), *d = at(tx + 1, ty + 1);
            if (!(a[3] | b[3] | c[3] | d[3])) continue;   // (nothing there: it stays as it is)
            const float fx = u - static_cast<float>(tx), fy = v - static_cast<float>(ty);
            const float k = cu * cv * opacity * tint_alpha;
            const Four src = ((texel(a) * (1 - fx) + texel(b) * fx) * (1 - fy) + (texel(c) * (1 - fx) + texel(d) * fx) * fy) * k;
            float* o = row + static_cast<size_t>(px) * 4;
            Four was;
            std::memcpy(&was, o, sizeof was);
            was = src + was * (1 - src[3]);
            std::memcpy(o, &was, sizeof was);
        }
    }
}

Raster resampled(const Raster& image, uint32_t width, uint32_t height) {
    if (image.width == width && image.height == height) return image;
    Canvas c(width, height);
    c.drawRaster(image, 0, 0, static_cast<float>(width), static_cast<float>(height));
    return c.toRaster();
}

void roundCorners(Raster& image, float rx, float ry) {
    const float w = static_cast<float>(image.width), h = static_cast<float>(image.height);
    rx = std::min(rx, w / 2);
    ry = std::min(ry, h / 2);
    if (rx <= 0 || ry <= 0 || image.empty()) return;
    for (uint32_t y = 0; y < image.height; ++y) {
        const float py = static_cast<float>(y) + 0.5f;
        const float dy = py < ry ? ry - py : py > h - ry ? py - (h - ry) : 0;
        if (dy == 0) continue;
        for (uint32_t x = 0; x < image.width; ++x) {
            const float px = static_cast<float>(x) + 0.5f;
            const float dx = px < rx ? rx - px : px > w - rx ? px - (w - rx) : 0;
            if (dx == 0) continue;
            // Distance outside the corner's ellipse, about in pixels.
            const float nx = dx / rx, ny = dy / ry;
            const float len = std::sqrt(nx * nx + ny * ny);
            const float grad = std::sqrt(nx * nx / (rx * rx) + ny * ny / (ry * ry)) / std::max(len, 1e-6f);
            const float outside = (len - 1) / std::max(grad, 1e-6f);
            const float cover = std::clamp(0.5f - outside, 0.0f, 1.0f);
            uint8_t& a = image.rgba[(static_cast<size_t>(y) * image.width + x) * 4 + 3];
            a = static_cast<uint8_t>(std::lround(a * cover));
        }
    }
}

Contours transformed(const Contours& contours, const Matrix& m) {
    Contours out = contours;
    for (auto& c : out)
        for (Point& p : c) p = m.apply(p);
    return out;
}

namespace {

// CSS Compositing's blend functions, of the backdrop's colour and the source's (straight, 0..1).
float blendChannel(BlendMode m, float cb, float cs) {
    const auto multiply = [](float b, float s) { return b * s; };
    const auto screen = [](float b, float s) { return b + s - b * s; };
    const auto hardLight = [&](float b, float s) { return s <= 0.5f ? multiply(b, 2 * s) : screen(b, 2 * s - 1); };
    switch (m) {
        case BlendMode::Multiply: return multiply(cb, cs);
        case BlendMode::Screen: return screen(cb, cs);
        case BlendMode::Overlay: return hardLight(cs, cb);
        case BlendMode::Darken: return std::min(cb, cs);
        case BlendMode::Lighten: return std::max(cb, cs);
        case BlendMode::ColorDodge:
            if (cb <= 0) return 0;
            if (cs >= 1) return 1;
            return std::min(1.0f, cb / (1 - cs));
        case BlendMode::ColorBurn:
            if (cb >= 1) return 1;
            if (cs <= 0) return 0;
            return 1 - std::min(1.0f, (1 - cb) / cs);
        case BlendMode::HardLight: return hardLight(cb, cs);
        case BlendMode::SoftLight: {
            if (cs <= 0.5f) return cb - (1 - 2 * cs) * cb * (1 - cb);
            const float d = cb <= 0.25f ? ((16 * cb - 12) * cb + 4) * cb : std::sqrt(cb);
            return cb + (2 * cs - 1) * (d - cb);
        }
        case BlendMode::Difference: return std::abs(cb - cs);
        case BlendMode::Exclusion: return cb + cs - 2 * cb * cs;
        default: return cs;
    }
}

struct Rgb {
    float r, g, b;
};
float lum(Rgb c) { return 0.3f * c.r + 0.59f * c.g + 0.11f * c.b; }
Rgb clipColor(Rgb c) {
    const float l = lum(c);
    const float n = std::min({c.r, c.g, c.b}), x = std::max({c.r, c.g, c.b});
    const auto each = [&](float v) {
        if (n < 0 && l - n > 0) v = l + (v - l) * l / (l - n);
        if (x > 1 && x - l > 0) v = l + (v - l) * (1 - l) / (x - l);
        return v;
    };
    return {each(c.r), each(c.g), each(c.b)};
}
Rgb setLum(Rgb c, float l) {
    const float d = l - lum(c);
    return clipColor({c.r + d, c.g + d, c.b + d});
}
float sat(Rgb c) { return std::max({c.r, c.g, c.b}) - std::min({c.r, c.g, c.b}); }
Rgb setSat(Rgb c, float s) {
    float* v[3] = {&c.r, &c.g, &c.b};
    std::sort(v, v + 3, [](const float* a, const float* b) { return *a < *b; });   // min, mid, max
    if (*v[2] > *v[0]) {
        *v[1] = (*v[1] - *v[0]) * s / (*v[2] - *v[0]);
        *v[2] = s;
    } else {
        *v[1] = *v[2] = 0;
    }
    *v[0] = 0;
    return c;
}
Rgb blendColor(BlendMode m, Rgb cb, Rgb cs) {
    switch (m) {
        case BlendMode::Hue: return setLum(setSat(cs, sat(cb)), lum(cb));
        case BlendMode::Saturation: return setLum(setSat(cb, sat(cs)), lum(cb));
        case BlendMode::Color: return setLum(cs, lum(cb));
        case BlendMode::Luminosity: return setLum(cb, lum(cs));
        default: return {blendChannel(m, cb.r, cs.r), blendChannel(m, cb.g, cs.g), blendChannel(m, cb.b, cs.b)};
    }
}

}  // namespace

void Canvas::composite(const Canvas& layer, float opacity, const Canvas* mask, BlendMode blend) {
    if (layer.width_ != width_ || layer.height_ != height_) return;
    if (mask && (mask->width_ != width_ || mask->height_ != height_)) return;
    // (Only where the layer has anything, and the mask.)
    std::array<int, 4> at{std::max(clip_x0_, layer.used_[0]), std::max(clip_y0_, layer.used_[1]), std::min(clip_x1_, layer.used_[2]), std::min(clip_y1_, layer.used_[3])};
    if (mask) at = {std::max(at[0], mask->used_[0]), std::max(at[1], mask->used_[1]), std::min(at[2], mask->used_[2]), std::min(at[3], mask->used_[3])};
    use(at[0], at[1], at[2], at[3]);
    for (int y = at[1]; y < at[3]; ++y)
        for (int x = at[0]; x < at[2]; ++x) {
            const size_t i = (static_cast<size_t>(y) * width_ + static_cast<size_t>(x)) * 4;
            const float k = opacity * (mask ? mask->px_[i + 3] : 1.0f);
            if (k <= 0) continue;
            if (layer.px_[i + 3] <= 0) continue;   // (nothing there)
            const float sa = layer.px_[i + 3] * k;
            const float ab = px_[i + 3];
            if (blend == BlendMode::Normal || sa <= 0 || ab <= 0) {
                px_[i] = layer.px_[i] * k + px_[i] * (1 - sa);
                px_[i + 1] = layer.px_[i + 1] * k + px_[i + 1] * (1 - sa);
                px_[i + 2] = layer.px_[i + 2] * k + px_[i + 2] * (1 - sa);
                px_[i + 3] = sa + ab * (1 - sa);
                continue;
            }
            if (blend == BlendMode::PlusLighter) {
                for (int c = 0; c < 4; ++c) px_[i + c] = std::min(1.0f, px_[i + c] + layer.px_[i + c] * k);
                continue;
            }
            // (Straight colours for the blend; premultiplied for the rest.)
            const float s_un = 1.0f / layer.px_[i + 3], b_un = 1.0f / ab;
            const Rgb cs{std::clamp(layer.px_[i] * s_un, 0.0f, 1.0f), std::clamp(layer.px_[i + 1] * s_un, 0.0f, 1.0f), std::clamp(layer.px_[i + 2] * s_un, 0.0f, 1.0f)};
            const Rgb cb{std::clamp(px_[i] * b_un, 0.0f, 1.0f), std::clamp(px_[i + 1] * b_un, 0.0f, 1.0f), std::clamp(px_[i + 2] * b_un, 0.0f, 1.0f)};
            const Rgb mixed = blendColor(blend, cb, cs);
            const float both = sa * ab;
            px_[i] = layer.px_[i] * k * (1 - ab) + px_[i] * (1 - sa) + both * mixed.r;
            px_[i + 1] = layer.px_[i + 1] * k * (1 - ab) + px_[i + 1] * (1 - sa) + both * mixed.g;
            px_[i + 2] = layer.px_[i + 2] * k * (1 - ab) + px_[i + 2] * (1 - sa) + both * mixed.b;
            px_[i + 3] = sa + ab * (1 - sa);
        }
}

void Canvas::composite(const Canvas& layer, CompositeOp op, const Canvas* mask) {
    if (layer.width_ != width_ || layer.height_ != height_) return;
    if (mask && (mask->width_ != width_ || mask->height_ != height_)) return;
    useAll();
    for (int y = clip_y0_; y < clip_y1_; ++y)
        for (int x = clip_x0_; x < clip_x1_; ++x) {
            const size_t i = (static_cast<size_t>(y) * width_ + static_cast<size_t>(x)) * 4;
            const float k = mask ? mask->px_[i + 3] : 1.0f;
            if (k <= 0) continue;
            const float as = layer.px_[i + 3], ab = px_[i + 3];
            float fa = 1, fb = 1 - as;   // each one's share: source over
            switch (op) {
                case CompositeOp::SourceOver: break;
                case CompositeOp::SourceIn: fa = ab; fb = 0; break;
                case CompositeOp::SourceOut: fa = 1 - ab; fb = 0; break;
                case CompositeOp::SourceAtop: fa = ab; fb = 1 - as; break;
                case CompositeOp::DestinationOver: fa = 1 - ab; fb = 1; break;
                case CompositeOp::DestinationIn: fa = 0; fb = as; break;
                case CompositeOp::DestinationOut: fa = 0; fb = 1 - as; break;
                case CompositeOp::DestinationAtop: fa = 1 - ab; fb = as; break;
                case CompositeOp::Xor: fa = 1 - ab; fb = 1 - as; break;
                case CompositeOp::Copy: fa = 1; fb = 0; break;
            }
            for (int c = 0; c < 4; ++c) {
                const float out = layer.px_[i + c] * fa + px_[i + c] * fb;
                px_[i + c] = out * k + px_[i + c] * (1 - k);
            }
        }
}

namespace {

// One box blur along rows (or, by stride, columns) of premultiplied RGBA, `r` each side.
void boxBlur(std::vector<float>& px, std::vector<float>& tmp, uint32_t n_lines, uint32_t length, size_t line_step, size_t step, int r) {
    if (r <= 0 || length == 0) return;
    const float k = 1.0f / static_cast<float>(2 * r + 1);
    for (uint32_t line = 0; line < n_lines; ++line) {
        const size_t base = line * line_step;
        for (uint32_t i = 0; i < length; ++i)
            for (int c = 0; c < 4; ++c) tmp[i * 4 + c] = px[base + i * step + c];
        float sum[4] = {0, 0, 0, 0};
        const auto at = [&](int64_t i, int c) { return i < 0 || i >= static_cast<int64_t>(length) ? 0.0f : tmp[static_cast<size_t>(i) * 4 + c]; };
        for (int64_t i = -r; i <= r; ++i)
            for (int c = 0; c < 4; ++c) sum[c] += at(i, c);
        for (uint32_t i = 0; i < length; ++i) {
            for (int c = 0; c < 4; ++c) {
                px[base + i * step + c] = sum[c] * k;
                sum[c] += at(static_cast<int64_t>(i) + r + 1, c) - at(static_cast<int64_t>(i) - r, c);
            }
        }
    }
}

}  // namespace

namespace {

// (The spec's box size for a deviation; past 100px of blur, no more.)
int blurRadius(float sd) {
    if (!(sd > 0.1f)) return 0;
    const int d = static_cast<int>(std::floor(std::min(sd, 100.0f) * 3 * std::sqrt(2 * 3.14159265f) / 4 + 0.5f));
    return std::max(1, d / 2);
}

}  // namespace

int Canvas::blurReach(float deviation) { return 3 * blurRadius(deviation); }

Canvas Canvas::cropped(const std::array<int, 4>& box) const {
    const int x0 = std::clamp(box[0], 0, static_cast<int>(width_)), y0 = std::clamp(box[1], 0, static_cast<int>(height_));
    const int x1 = std::clamp(box[2], x0, static_cast<int>(width_)), y1 = std::clamp(box[3], y0, static_cast<int>(height_));
    Canvas out(static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0));
    out.useAll();
    const size_t row = static_cast<size_t>(x1 - x0) * 4;
    for (int y = y0; y < y1 && row; ++y)
        std::memcpy(&out.px_[static_cast<size_t>(y - y0) * row], &px_[(static_cast<size_t>(y) * width_ + static_cast<size_t>(x0)) * 4], row * sizeof(float));
    return out;
}

void Canvas::put(const Canvas& part, int x, int y) {
    const int x0 = std::max(0, x), x1 = static_cast<int>(std::min<int64_t>(width_, static_cast<int64_t>(x) + part.width_));
    const int y0 = std::max(0, y), y1 = static_cast<int>(std::min<int64_t>(height_, static_cast<int64_t>(y) + part.height_));
    if (x1 <= x0) return;
    use(x0, y0, x1, y1);
    for (int row = y0; row < y1; ++row)
        std::memcpy(&px_[(static_cast<size_t>(row) * width_ + static_cast<size_t>(x0)) * 4],
                    &part.px_[(static_cast<size_t>(row - y) * part.width_ + static_cast<size_t>(x0 - x)) * 4], static_cast<size_t>(x1 - x0) * 4 * sizeof(float));
}

void Canvas::gaussianBlur(float sx, float sy) {
    const int rx = blurRadius(sx), ry = blurRadius(sy);
    useAll();
    std::vector<float> tmp(static_cast<size_t>(std::max(width_, height_)) * 4);
    for (int pass = 0; pass < 3; ++pass) {
        boxBlur(px_, tmp, height_, width_, static_cast<size_t>(width_) * 4, 4, rx);
        boxBlur(px_, tmp, width_, height_, 4, static_cast<size_t>(width_) * 4, ry);
    }
}

void Canvas::offset(int dx, int dy) {
    if (dx == 0 && dy == 0) return;
    useAll();
    std::vector<float> out(px_.size(), 0.0f);
    for (int64_t y = 0; y < height_; ++y) {
        const int64_t sy = y - dy;
        if (sy < 0 || sy >= height_) continue;
        for (int64_t x = 0; x < width_; ++x) {
            const int64_t sx = x - dx;
            if (sx < 0 || sx >= width_) continue;
            std::memcpy(&out[(static_cast<size_t>(y) * width_ + x) * 4], &px_[(static_cast<size_t>(sy) * width_ + sx) * 4], 4 * sizeof(float));
        }
    }
    px_ = std::move(out);
}

void Canvas::alphaOnly() {
    for (size_t i = 0; i < px_.size(); i += 4) px_[i] = px_[i + 1] = px_[i + 2] = 0;
}

void Canvas::flood(Color color, float opacity) {
    useAll();
    const float a = color.a / 255.0f * std::clamp(opacity, 0.0f, 1.0f);
    const float r = color.r / 255.0f * a, g = color.g / 255.0f * a, b = color.b / 255.0f * a;
    for (size_t i = 0; i < px_.size(); i += 4) {
        px_[i] = r;
        px_[i + 1] = g;
        px_[i + 2] = b;
        px_[i + 3] = a;
    }
}

void Canvas::colorMatrix(const std::array<float, 20>& m, bool linear) {
    useAll();
    const auto to_linear = [](float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); };
    const auto from_linear = [](float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1 / 2.4f) - 0.055f; };
    for (size_t i = 0; i < px_.size(); i += 4) {
        const float a = px_[i + 3];
        float in[4] = {0, 0, 0, a}, out[4];
        for (int c = 0; c < 3 && a > 0; ++c) {
            in[c] = std::clamp(px_[i + c] / a, 0.0f, 1.0f);
            if (linear) in[c] = to_linear(in[c]);
        }
        for (int r = 0; r < 4; ++r) {
            out[r] = m[r * 5 + 4];
            for (int c = 0; c < 4; ++c) out[r] += m[r * 5 + c] * in[c];
            out[r] = std::clamp(out[r], 0.0f, 1.0f);
        }
        for (int c = 0; c < 3; ++c) px_[i + c] = (linear ? from_linear(out[c]) : out[c]) * out[3];
        px_[i + 3] = out[3];
    }
}

Canvas::Covered Canvas::covered() const {
    Covered out;
    int x0 = static_cast<int>(width_), y0 = static_cast<int>(height_), x1 = 0, y1 = 0;
    for (int y = used_[1]; y < used_[3]; ++y)
        for (int x = used_[0]; x < used_[2]; ++x)
            if (px_[(static_cast<size_t>(y) * width_ + static_cast<size_t>(x)) * 4 + 3] > 0) {
                x0 = std::min(x0, x);
                x1 = std::max(x1, x + 1);
                y0 = std::min(y0, y);
                y1 = y + 1;
            }
    if (x1 <= x0) return out;   // (nothing)
    out.box = {x0, y0, x1, y1};
    // (Added up from slices of each pixel: as good as all of it.)
    for (int y = y0; y < y1 && out.whole; ++y)
        for (int x = x0; x < x1 && out.whole; ++x) out.whole = px_[(static_cast<size_t>(y) * width_ + static_cast<size_t>(x)) * 4 + 3] > 0.9999f;
    return out;
}

void Canvas::keepWhere(const Canvas& by, bool inside) {
    if (by.width_ != width_ || by.height_ != height_) return;
    for (size_t i = 0; i < px_.size(); i += 4) {
        const float k = inside ? by.px_[i + 3] : 1 - by.px_[i + 3];
        for (int c = 0; c < 4; ++c) px_[i + c] *= k;
    }
}

void Canvas::clearRect(int x, int y, int w, int h) {
    const int x0 = std::max(0, x), y0 = std::max(0, y);
    const int x1 = std::min<int64_t>(width_, static_cast<int64_t>(x) + w), y1 = std::min<int64_t>(height_, static_cast<int64_t>(y) + h);
    for (int row = y0; row < y1; ++row)
        for (int col = x0; col < x1; ++col) std::memset(&px_[(static_cast<size_t>(row) * width_ + col) * 4], 0, 4 * sizeof(float));
}

Raster Canvas::readRect(int x, int y, int w, int h) const {
    Raster r;
    r.width = static_cast<uint32_t>(std::max(0, w));
    r.height = static_cast<uint32_t>(std::max(0, h));
    r.rgba.assign(static_cast<size_t>(r.width) * r.height * 4, 0);
    for (uint32_t row = 0; row < r.height; ++row) {
        const int64_t sy = static_cast<int64_t>(y) + row;
        if (sy < 0 || sy >= height_) continue;
        for (uint32_t col = 0; col < r.width; ++col) {
            const int64_t sx = static_cast<int64_t>(x) + col;
            if (sx < 0 || sx >= width_) continue;
            const float* p = &px_[(static_cast<size_t>(sy) * width_ + static_cast<size_t>(sx)) * 4];
            uint8_t* o = &r.rgba[(static_cast<size_t>(row) * r.width + col) * 4];
            const float a = p[3];
            if (a <= 0) continue;
            o[0] = toByte(p[0] / a);
            o[1] = toByte(p[1] / a);
            o[2] = toByte(p[2] / a);
            o[3] = toByte(a);
        }
    }
    return r;
}

void Canvas::writeRect(const Raster& image, int dx, int dy) {
    useAll();
    for (uint32_t row = 0; row < image.height; ++row) {
        const int64_t ty = static_cast<int64_t>(dy) + row;
        if (ty < 0 || ty >= height_) continue;
        for (uint32_t col = 0; col < image.width; ++col) {
            const int64_t tx = static_cast<int64_t>(dx) + col;
            if (tx < 0 || tx >= width_) continue;
            const uint8_t* i = &image.rgba[(static_cast<size_t>(row) * image.width + col) * 4];
            float* p = &px_[(static_cast<size_t>(ty) * width_ + static_cast<size_t>(tx)) * 4];
            const float a = i[3] / 255.0f;
            p[0] = i[0] / 255.0f * a;
            p[1] = i[1] / 255.0f * a;
            p[2] = i[2] / 255.0f * a;
            p[3] = a;
        }
    }
}

Raster Canvas::toRaster() const {
    Raster r;
    r.width = width_;
    r.height = height_;
    r.rgba.resize(static_cast<size_t>(width_) * height_ * 4);
    // One division a pixel, not three; nothing at all where nothing was drawn (the
    // bytes are zero already). Branch-free clamping, which the compiler vectorizes.
    const float* p = px_.data();
    uint8_t* out = r.rgba.data();
    const auto byte = [](float v) { return static_cast<uint8_t>(std::min(std::max(v * 255.0f + 0.5f, 0.0f), 255.0f)); };
    for (size_t i = 0, n = px_.size(); i < n; i += 4) {
        const float a = p[i + 3];
        if (!(a > 0)) continue;
        const float inv = 1.0f / a;
        out[i] = byte(p[i] * inv);
        out[i + 1] = byte(p[i + 1] * inv);
        out[i + 2] = byte(p[i + 2] * inv);
        out[i + 3] = byte(a);
    }
    return r;
}

// ── Shapes ───────────────────────────────────────────────────────────────────

namespace {

int arcSegments(float radius, float sweep, float scale) {
    const float r = std::max(0.01f, radius * std::max(scale, 0.01f));
    // Each segment's chord strays at most a fifth of a pixel from the arc.
    const float tol = 0.1f;
    const float step = r <= tol ? kPi / 2 : 2 * std::acos(std::max(-1.0f, 1 - tol / r));
    const float n = std::ceil(std::fabs(sweep) / std::max(step, 0.01f));
    if (!(n >= 1)) return 1;
    return static_cast<int>(std::min(n, 1024.0f));
}

}  // namespace

void appendEllipseArc(std::vector<Point>& out, float cx, float cy, float rx, float ry, float a0, float a1, float scale) {
    const int n = arcSegments(std::max(rx, ry), a1 - a0, scale);
    // Chords cut inside the arc: push them out so the area comes out the same.
    const float step = std::fabs(a1 - a0) / static_cast<float>(n);
    if (step > 1e-4f) {
        const float k = std::sqrt(step / std::sin(step));
        rx *= k;
        ry *= k;
    }
    for (int i = 0; i <= n; ++i) {
        const float a = a0 + (a1 - a0) * static_cast<float>(i) / static_cast<float>(n);
        out.push_back({cx + rx * std::cos(a), cy + ry * std::sin(a)});
    }
}

namespace {

float signedArea(const std::vector<Point>& c) {
    float a = 0;
    for (size_t i = 0; i < c.size(); ++i) {
        const Point& p = c[i];
        const Point& q = c[(i + 1) % c.size()];
        a += p.x * q.y - q.x * p.y;
    }
    return a / 2;
}

void addOriented(Contours& out, std::vector<Point> c) {
    if (c.size() < 3) return;
    if (signedArea(c) < 0) std::reverse(c.begin(), c.end());
    out.push_back(std::move(c));
}

}  // namespace

Contours roundedRect(float x, float y, float w, float h, float rx, float ry) {
    rx = std::clamp(rx, 0.0f, w / 2);
    ry = std::clamp(ry, 0.0f, h / 2);
    std::vector<Point> c;
    if (rx <= 0 || ry <= 0) {
        c = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
    } else {
        appendEllipseArc(c, x + w - rx, y + ry, rx, ry, -kPi / 2, 0, 1);
        appendEllipseArc(c, x + w - rx, y + h - ry, rx, ry, 0, kPi / 2, 1);
        appendEllipseArc(c, x + rx, y + h - ry, rx, ry, kPi / 2, kPi, 1);
        appendEllipseArc(c, x + rx, y + ry, rx, ry, kPi, 3 * kPi / 2, 1);
    }
    return {c};
}

Contours ellipse(float cx, float cy, float rx, float ry, float scale) {
    std::vector<Point> c;
    if (rx <= 0 || ry <= 0) return {};
    appendEllipseArc(c, cx, cy, rx, ry, 0, 2 * kPi, scale);
    c.pop_back();
    return {c};
}

Contours strokeOutline(const std::vector<Point>& in, bool closed, const StrokeStyle& style, float scale) {
    Contours out;
    const float h = style.width / 2;
    if (h <= 0 || in.empty()) return out;
    std::vector<Point> pts;
    for (const Point& p : in)
        if (finite(p) && (pts.empty() || std::hypot(p.x - pts.back().x, p.y - pts.back().y) > 1e-6f)) pts.push_back(p);
    if (closed && pts.size() > 1 && std::hypot(pts.front().x - pts.back().x, pts.front().y - pts.back().y) <= 1e-6f) pts.pop_back();
    if (pts.empty()) return out;   // none of them anywhere that can be drawn
    const auto disc = [&](Point c) {
        for (auto& e : ellipse(c.x, c.y, h, h, scale)) addOriented(out, std::move(e));
    };
    if (pts.size() == 1) {
        // A zero-length line still shows its caps.
        if (style.cap == 1) disc(pts[0]);
        else if (style.cap == 2) addOriented(out, {{pts[0].x - h, pts[0].y - h}, {pts[0].x + h, pts[0].y - h}, {pts[0].x + h, pts[0].y + h}, {pts[0].x - h, pts[0].y + h}});
        return out;
    }
    const size_t n = pts.size();
    const size_t segs = closed ? n : n - 1;
    const auto dirOf = [&](size_t i) {
        const Point a = pts[i % n], b = pts[(i + 1) % n];
        const float len = std::hypot(b.x - a.x, b.y - a.y);
        return Point{(b.x - a.x) / len, (b.y - a.y) / len};
    };
    for (size_t i = 0; i < segs; ++i) {
        const Point a = pts[i], b = pts[(i + 1) % n];
        const Point d = dirOf(i);
        const Point nn{-d.y * h, d.x * h};
        addOriented(out, {{a.x + nn.x, a.y + nn.y}, {b.x + nn.x, b.y + nn.y}, {b.x - nn.x, b.y - nn.y}, {a.x - nn.x, a.y - nn.y}});
    }
    // Joins, where two segments meet.
    const size_t first_join = closed ? 0 : 1;
    const size_t last_join = closed ? n : n - 1;
    for (size_t j = first_join; j < last_join; ++j) {
        const Point v = pts[j % n];
        const Point d1 = dirOf((j + n - 1) % n), d2 = dirOf(j % n);
        const float cross = d1.x * d2.y - d1.y * d2.x;
        const float dot = d1.x * d2.x + d1.y * d2.y;
        if (std::fabs(cross) < 1e-6f && dot > 0) continue;   // straight on
        if (style.join == 1) {
            disc(v);
            continue;
        }
        const float s = cross > 0 ? -1.0f : 1.0f;   // the outside of the turn
        const Point a{v.x - s * d1.y * h, v.y + s * d1.x * h};
        const Point b{v.x - s * d2.y * h, v.y + s * d2.x * h};
        bool mitred = false;
        if (style.join == 0) {
            // The miter's length over the stroke width is 1 / sin(half the angle between them).
            const float theta = std::acos(std::clamp(-dot, -1.0f, 1.0f));
            const float ratio = 1.0f / std::max(1e-6f, std::sin(theta / 2));
            if (ratio <= style.miter_limit) {
                const float denom = d1.x * d2.y - d1.y * d2.x;
                if (std::fabs(denom) > 1e-6f) {
                    const float t = ((b.x - a.x) * d2.y - (b.y - a.y) * d2.x) / denom;
                    const Point m{a.x + d1.x * t, a.y + d1.y * t};
                    addOriented(out, {v, a, m, b});
                    mitred = true;
                }
            }
        }
        if (!mitred) addOriented(out, {v, a, b});
    }
    if (!closed) {
        for (int end = 0; end < 2; ++end) {
            const Point p = end == 0 ? pts.front() : pts.back();
            Point d = end == 0 ? dirOf(0) : dirOf(n - 2);
            if (end == 0) d = {-d.x, -d.y};   // pointing out of the line
            if (style.cap == 1) {
                disc(p);
            } else if (style.cap == 2) {
                const Point nn{-d.y * h, d.x * h};
                const Point q{p.x + d.x * h, p.y + d.y * h};
                addOriented(out, {{p.x + nn.x, p.y + nn.y}, {q.x + nn.x, q.y + nn.y}, {q.x - nn.x, q.y - nn.y}, {p.x - nn.x, p.y - nn.y}});
            }
        }
    }
    return out;
}

// ── Curves, as points ────────────────────────────────────────────────────────

namespace {

// Clamped as a float: a hostile path's lengths don't fit an int.
int segmentCount(float n, int most) {
    if (!(n >= 1)) return 1;
    return static_cast<int>(std::min(n, static_cast<float>(most)));
}

int curveSegments(float length, float scale) {
    return segmentCount(std::ceil(std::sqrt(std::max(0.0f, length * scale)) * 1.2f), 512);
}

}  // namespace

void appendQuadratic(std::vector<Point>& line, Point p0, Point p1, Point p2, float scale) {
    const float len = std::hypot(p1.x - p0.x, p1.y - p0.y) + std::hypot(p2.x - p1.x, p2.y - p1.y);
    const int n = curveSegments(len, scale);
    for (int k = 1; k <= n; ++k) {
        const float t = static_cast<float>(k) / static_cast<float>(n), u = 1 - t;
        line.push_back({u * u * p0.x + 2 * u * t * p1.x + t * t * p2.x, u * u * p0.y + 2 * u * t * p1.y + t * t * p2.y});
    }
}

void appendCubic(std::vector<Point>& line, Point p0, Point p1, Point p2, Point p3, float scale) {
    const float len = std::hypot(p1.x - p0.x, p1.y - p0.y) + std::hypot(p2.x - p1.x, p2.y - p1.y) + std::hypot(p3.x - p2.x, p3.y - p2.y);
    const int n = curveSegments(len, scale);
    for (int k = 1; k <= n; ++k) {
        const float t = static_cast<float>(k) / static_cast<float>(n), u = 1 - t;
        line.push_back({u * u * u * p0.x + 3 * u * u * t * p1.x + 3 * u * t * t * p2.x + t * t * t * p3.x,
                        u * u * u * p0.y + 3 * u * u * t * p1.y + 3 * u * t * t * p2.y + t * t * t * p3.y});
    }
}

void appendArcTo(std::vector<Point>& line, Point p0, float rx, float ry, float turn, bool large, bool sweep, Point p1, float scale) {
    rx = std::fabs(rx);
    ry = std::fabs(ry);
    if (p0.x == p1.x && p0.y == p1.y) return;
    if (rx == 0 || ry == 0) {
        line.push_back(p1);
        return;
    }
    // The endpoint form made a centre form: SVG's implementation notes, F.6.5.
    const float phi = turn * kPi / 180.0f, cs = std::cos(phi), sn = std::sin(phi);
    const float dx = (p0.x - p1.x) / 2, dy = (p0.y - p1.y) / 2;
    const float x1 = cs * dx + sn * dy, y1 = -sn * dx + cs * dy;
    const float lambda = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry);
    if (lambda > 1) {
        rx *= std::sqrt(lambda);
        ry *= std::sqrt(lambda);
    }
    const float num = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
    const float den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
    float coef = den > 0 ? std::sqrt(std::max(0.0f, num / den)) : 0;
    if (large == sweep) coef = -coef;
    const float cxp = coef * rx * y1 / ry, cyp = -coef * ry * x1 / rx;
    const float ccx = cs * cxp - sn * cyp + (p0.x + p1.x) / 2, ccy = sn * cxp + cs * cyp + (p0.y + p1.y) / 2;
    const auto angle = [](float ux, float uy, float vx, float vy) {
        return std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
    };
    const float t1 = angle(1, 0, (x1 - cxp) / rx, (y1 - cyp) / ry);
    float dt = angle((x1 - cxp) / rx, (y1 - cyp) / ry, (-x1 - cxp) / rx, (-y1 - cyp) / ry);
    if (!sweep && dt > 0) dt -= 2 * kPi;
    else if (sweep && dt < 0) dt += 2 * kPi;
    const int n = arcSegments(std::max(rx, ry), dt, scale);
    for (int k = 1; k <= n; ++k) {
        const float t = t1 + dt * static_cast<float>(k) / static_cast<float>(n);
        const float ex = rx * std::cos(t), ey = ry * std::sin(t);
        line.push_back(k == n ? p1 : Point{cs * ex - sn * ey + ccx, sn * ex + cs * ey + ccy});
    }
}

}  // namespace fbx::raster
