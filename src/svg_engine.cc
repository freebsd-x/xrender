#include "xrender/svg_engine.h"
#include "xrender/raster.h"
#include <memory>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>
#include <array>
#include <cmath>
#include <cctype>
#include <cstdint>
#include <algorithm>
#include <optional>

namespace fbx::xrender {
namespace {

// ── Basic types ───────────────────────────────────────────────────────────────
using raster::Matrix;
using raster::Point;
struct RGBA { float r{0}, g{0}, b{0}, a{0}; };
constexpr float kPi = 3.14159265358979323846f;

// What a drawing asks for that isn't drawn here (SvgEngine::unsupported); each once.
using Notes = std::vector<std::string>;
void note(Notes* notes, std::string what) {
    if (notes && std::find(notes->begin(), notes->end(), what) == notes->end()) notes->push_back(std::move(what));
}

// ── Tiny string helpers ───────────────────────────────────────────────────────
bool isNumStart(char c) { return std::isdigit((unsigned char)c) || c == '-' || c == '+' || c == '.'; }

// Read the attribute value name="..." (or name='...') from within a tag string.
std::optional<std::string> attr(std::string_view tag, std::string_view name) {
    // Match name followed by optional spaces + '='. Scan so "x1" doesn't match "x".
    size_t pos = 0;
    while ((pos = tag.find(name, pos)) != std::string_view::npos) {
        // preceding char must be a delimiter (space/start), so "stroke-width"
        // isn't hit when searching for "width".
        bool okPrev = (pos == 0) || tag[pos - 1] == ' ' || tag[pos - 1] == '\t' ||
                      tag[pos - 1] == '\n' || tag[pos - 1] == '\r';
        size_t after = pos + name.size();
        size_t q = after;
        while (q < tag.size() && (tag[q] == ' ' || tag[q] == '\t')) ++q;
        if (okPrev && q < tag.size() && tag[q] == '=') {
            size_t v = q + 1;
            while (v < tag.size() && (tag[v] == ' ' || tag[v] == '\t')) ++v;
            if (v < tag.size() && (tag[v] == '"' || tag[v] == '\'')) {
                char quote = tag[v];
                size_t end = tag.find(quote, v + 1);
                if (end != std::string_view::npos)
                    return std::string(tag.substr(v + 1, end - v - 1));
            }
        }
        pos = after;
    }
    return std::nullopt;
}

// Pull a sub-property out of a style="a:b;c:d" attribute.
std::optional<std::string> styleProp(const std::string& style, std::string_view key) {
    size_t pos = 0;
    while ((pos = style.find(key, pos)) != std::string::npos) {
        size_t c = pos + key.size();
        while (c < style.size() && (style[c] == ' ')) ++c;
        if (c < style.size() && style[c] == ':') {
            size_t v = c + 1;
            while (v < style.size() && style[v] == ' ') ++v;
            size_t end = style.find(';', v);
            if (end == std::string::npos) end = style.size();
            std::string val = style.substr(v, end - v);
            while (!val.empty() && (val.back() == ' ')) val.pop_back();
            return val;
        }
        pos = c;
    }
    return std::nullopt;
}

float toFloat(const std::string& s, float def = 0.0f) {
    try { return std::stof(s); } catch (...) { return def; }
}

// Parse a colour token: #rgb, #rrggbb, a few named colours. Alpha stays 1.
std::optional<RGBA> parseColor(std::string s) {
    // trim
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    while (!s.empty() && s.back() == ' ') s.pop_back();
    if (s.empty() || s == "none" || s == "transparent") return std::nullopt;
    auto mk = [](int r, int g, int b) {
        return RGBA{r / 255.0f, g / 255.0f, b / 255.0f, 1.0f};
    };
    if (s[0] == '#') {
        std::string h = s.substr(1);
        auto hx = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return 0;
        };
        if (h.size() == 3) return mk(hx(h[0]) * 17, hx(h[1]) * 17, hx(h[2]) * 17);
        if (h.size() >= 6) return mk(hx(h[0]) * 16 + hx(h[1]),
                                     hx(h[2]) * 16 + hx(h[3]),
                                     hx(h[4]) * 16 + hx(h[5]));
        return std::nullopt;
    }
    if (s.rfind("rgb(", 0) == 0 && s.back() == ')') {
        int v[3] = {0, 0, 0}, n = 0;
        size_t i = 4;
        while (n < 3 && i < s.size()) {
            size_t used = 0;
            float f = 0;
            try { f = std::stof(s.substr(i), &used); } catch (...) { return std::nullopt; }
            i += used;
            if (i < s.size() && s[i] == '%') { f = f * 2.55f; ++i; }
            v[n++] = std::clamp(static_cast<int>(f + 0.5f), 0, 255);
            while (i < s.size() && (s[i] == ' ' || s[i] == ',')) ++i;
        }
        if (n == 3) return mk(v[0], v[1], v[2]);
        return std::nullopt;
    }
    if (s == "white")  return mk(255, 255, 255);
    if (s == "black")  return mk(0, 0, 0);
    if (s == "red")    return mk(255, 0, 0);
    if (s == "green")  return mk(0, 128, 0);
    if (s == "blue")   return mk(0, 0, 255);
    if (s == "gray" || s == "grey") return mk(128, 128, 128);
    return std::nullopt;
}

// ── Paths ─────────────────────────────────────────────────────────────────────
// A subpath is a line of points; curves and arcs are flattened here, as finely as
// the size they are drawn at (scale: device pixels a unit) needs.
struct Sub { std::vector<Point> pts; bool closed{false}; };

struct NumReader {
    std::string_view s; size_t i{0};
    bool next(float& out) {
        while (i < s.size() && (s[i] == ' ' || s[i] == ',' || s[i] == '\n' ||
                                s[i] == '\t' || s[i] == '\r')) ++i;
        if (i >= s.size() || !isNumStart(s[i])) return false;
        size_t start = i;
        if (s[i] == '+' || s[i] == '-') ++i;
        bool dot = false, exp = false;
        while (i < s.size()) {
            char c = s[i];
            if (std::isdigit((unsigned char)c)) { ++i; }
            else if (c == '.' && !dot && !exp) { dot = true; ++i; }
            else if ((c == 'e' || c == 'E') && !exp) { exp = true; ++i;
                     if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i; }
            else break;
        }
        out = toFloat(std::string(s.substr(start, i - start)));
        return true;
    }
    // An arc's flags are one digit each and may be written with nothing between.
    bool flag(float& out) {
        while (i < s.size() && (s[i] == ' ' || s[i] == ',' || s[i] == '\n' ||
                                s[i] == '\t' || s[i] == '\r')) ++i;
        if (i >= s.size() || (s[i] != '0' && s[i] != '1')) return false;
        out = s[i++] == '1' ? 1.0f : 0.0f;
        return true;
    }
};

std::vector<Sub> parsePathData(std::string_view d, float scale) {
    std::vector<Sub> subs;
    Sub cur;
    Point pt{0, 0}, start{0, 0};
    Point prevCtrl{0, 0};
    char prevCmd = 0;
    NumReader r{d, 0};
    size_t i = 0;
    auto flushOpen = [&]() {
        if (!cur.pts.empty()) subs.push_back(cur);
        cur = Sub{};
    };
    // After a close, drawing goes on from the subpath's start without a move.
    auto begun = [&]() { if (cur.pts.empty()) cur.pts.push_back(pt); };
    while (i < d.size()) {
        char c = d[i];
        if (std::isspace((unsigned char)c) || c == ',') { ++i; continue; }
        char cmd;
        if (std::isalpha((unsigned char)c)) { cmd = c; ++i; }
        else if (prevCmd != 0) { cmd = prevCmd; }  // implicit repeat
        else break;
        r.i = i;
        bool rel = std::islower((unsigned char)cmd);
        char C = (char)std::toupper((unsigned char)cmd);
        auto rd = [&](float& v) { bool ok = r.next(v); i = r.i; return ok; };
        auto fl = [&](float& v) { bool ok = r.flag(v); i = r.i; return ok; };
        if (C == 'M') {
            float x, y; if (!rd(x) || !rd(y)) break;
            if (rel) { x += pt.x; y += pt.y; }
            flushOpen();
            pt = {x, y}; start = pt;
            cur.pts.push_back(pt);
            prevCmd = rel ? 'l' : 'L';  // subsequent implicit = lineto
        } else if (C == 'L') {
            float x, y; if (!rd(x) || !rd(y)) break;
            if (rel) { x += pt.x; y += pt.y; }
            begun(); pt = {x, y}; cur.pts.push_back(pt); prevCmd = cmd;
        } else if (C == 'H') {
            float x; if (!rd(x)) break; if (rel) x += pt.x;
            begun(); pt.x = x; cur.pts.push_back(pt); prevCmd = cmd;
        } else if (C == 'V') {
            float y; if (!rd(y)) break; if (rel) y += pt.y;
            begun(); pt.y = y; cur.pts.push_back(pt); prevCmd = cmd;
        } else if (C == 'C') {
            float x1,y1,x2,y2,x,y;
            if (!rd(x1)||!rd(y1)||!rd(x2)||!rd(y2)||!rd(x)||!rd(y)) break;
            if (rel){x1+=pt.x;y1+=pt.y;x2+=pt.x;y2+=pt.y;x+=pt.x;y+=pt.y;}
            begun(); raster::appendCubic(cur.pts, pt, {x1,y1}, {x2,y2}, {x,y}, scale);
            prevCtrl={x2,y2}; pt={x,y}; prevCmd=cmd;
        } else if (C == 'S') {
            float x2,y2,x,y; if (!rd(x2)||!rd(y2)||!rd(x)||!rd(y)) break;
            if (rel){x2+=pt.x;y2+=pt.y;x+=pt.x;y+=pt.y;}
            char P = (char)std::toupper((unsigned char)prevCmd);
            Point c1 = (P=='C'||P=='S') ? Point{2*pt.x-prevCtrl.x, 2*pt.y-prevCtrl.y} : pt;
            begun(); raster::appendCubic(cur.pts, pt, c1, {x2,y2}, {x,y}, scale);
            prevCtrl={x2,y2}; pt={x,y}; prevCmd=cmd;
        } else if (C == 'Q') {
            float x1,y1,x,y; if (!rd(x1)||!rd(y1)||!rd(x)||!rd(y)) break;
            if (rel){x1+=pt.x;y1+=pt.y;x+=pt.x;y+=pt.y;}
            begun(); raster::appendQuadratic(cur.pts, pt, {x1,y1}, {x,y}, scale);
            prevCtrl={x1,y1}; pt={x,y}; prevCmd=cmd;
        } else if (C == 'T') {
            float x,y; if (!rd(x)||!rd(y)) break;
            if (rel){x+=pt.x;y+=pt.y;}
            char P = (char)std::toupper((unsigned char)prevCmd);
            Point c1 = (P=='Q'||P=='T') ? Point{2*pt.x-prevCtrl.x, 2*pt.y-prevCtrl.y} : pt;
            begun(); raster::appendQuadratic(cur.pts, pt, c1, {x,y}, scale);
            prevCtrl=c1; pt={x,y}; prevCmd=cmd;
        } else if (C == 'A') {
            float rx,ry,rot,laf,sf,x,y;
            if(!rd(rx)||!rd(ry)||!rd(rot)||!fl(laf)||!fl(sf)||!rd(x)||!rd(y)) break;
            if (rel){x+=pt.x;y+=pt.y;}
            begun(); raster::appendArcTo(cur.pts, pt, rx, ry, rot * kPi / 180.0f, laf!=0, sf!=0, {x,y}, scale);
            if (cur.pts.back().x != x || cur.pts.back().y != y) cur.pts.push_back({x, y});
            pt={x,y}; prevCmd=cmd;
        } else if (C == 'Z') {
            cur.closed = true;
            if (!cur.pts.empty()) subs.push_back(cur);
            cur = Sub{};
            pt = start;
            prevCmd = cmd;
        } else {
            break;   // not path data: what was read so far is drawn
        }
    }
    flushOpen();
    return subs;
}

std::vector<Sub> closedSubs(const raster::Contours& contours) {
    std::vector<Sub> subs;
    for (const auto& c : contours) subs.push_back({c, true});
    return subs;
}

// ── Transforms ────────────────────────────────────────────────────────────────
// transform="translate(..) scale(..) ...": the leftmost is the outermost.
Matrix parseTransform(std::string_view s, Notes* notes) {
    Matrix m;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (std::isspace((unsigned char)s[i]) || s[i] == ',')) ++i;
        size_t open = s.find('(', i);
        size_t close = open == std::string_view::npos ? open : s.find(')', open);
        if (close == std::string_view::npos) break;
        std::string name(s.substr(i, open - i));
        while (!name.empty() && std::isspace((unsigned char)name.back())) name.pop_back();
        NumReader r{s.substr(open + 1, close - open - 1), 0};
        float v[6]; int n = 0;
        while (n < 6 && r.next(v[n])) ++n;
        Matrix t;
        if (name == "translate" && n >= 1) t = Matrix::translate(v[0], n >= 2 ? v[1] : 0);
        else if (name == "scale" && n >= 1) t = Matrix::scaling(v[0], n >= 2 ? v[1] : v[0]);
        else if (name == "rotate" && n >= 1) {
            const float a = v[0] * kPi / 180.0f;
            t = Matrix{std::cos(a), std::sin(a), -std::sin(a), std::cos(a), 0, 0};
            if (n >= 3) t = Matrix::translate(v[1], v[2]).after(t).after(Matrix::translate(-v[1], -v[2]));
        }
        else if (name == "skewX" && n >= 1) t = Matrix{1, 0, std::tan(v[0] * kPi / 180.0f), 1, 0, 0};
        else if (name == "skewY" && n >= 1) t = Matrix{1, std::tan(v[0] * kPi / 180.0f), 0, 1, 0, 0};
        else if (name == "matrix" && n == 6) t = Matrix{v[0], v[1], v[2], v[3], v[4], v[5]};
        else note(notes, "transform " + name);
        m = m.after(t);
        i = close + 1;
    }
    return m;
}

// ── Gradients ─────────────────────────────────────────────────────────────────
struct Gradient {
    std::string id;
    float x1{0}, y1{0}, x2{1}, y2{0};
    bool user_space{false};   // else fractions of the painted shape's box
    Matrix transform;
    std::vector<raster::ColorStop> stops;
};

float parseCoord(const std::string& s, float def) {
    if (s.empty()) return def;
    if (s.back() == '%') return toFloat(s.substr(0, s.size()-1)) / 100.0f;
    return toFloat(s, def);
}

uint8_t byteOf(float v) { return (uint8_t)std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f); }

std::vector<Gradient> parseGradients(std::string_view svg, Notes* notes) {
    std::vector<Gradient> grads;
    size_t pos = 0;
    while ((pos = svg.find("<linearGradient", pos)) != std::string_view::npos) {
        size_t tagEnd = svg.find('>', pos);
        if (tagEnd == std::string_view::npos) break;
        std::string_view tag = svg.substr(pos, tagEnd - pos);
        const bool alone = !tag.empty() && tag.back() == '/';
        size_t blockEnd = alone ? tagEnd : svg.find("</linearGradient", pos);
        if (blockEnd == std::string_view::npos) break;
        Gradient g;
        if (auto v = attr(tag, "id")) g.id = *v;
        if (auto v = attr(tag, "x1")) g.x1 = parseCoord(*v, 0);
        if (auto v = attr(tag, "y1")) g.y1 = parseCoord(*v, 0);
        if (auto v = attr(tag, "x2")) g.x2 = parseCoord(*v, 1);
        if (auto v = attr(tag, "y2")) g.y2 = parseCoord(*v, 0);
        g.user_space = attr(tag, "gradientUnits").value_or("") == "userSpaceOnUse";
        if (auto v = attr(tag, "gradientTransform")) g.transform = parseTransform(*v, notes);
        if (attr(tag, "href") || attr(tag, "xlink:href")) note(notes, "a gradient that takes another's stops (href)");
        if (auto v = attr(tag, "spreadMethod"); v && *v != "pad") note(notes, "spreadMethod " + *v);
        std::string_view body = svg.substr(tagEnd, blockEnd - tagEnd);
        size_t sp = 0;
        while ((sp = body.find("<stop", sp)) != std::string_view::npos) {
            size_t se = body.find('>', sp);
            if (se == std::string_view::npos) break;
            std::string_view st = body.substr(sp, se - sp);
            raster::ColorStop stop;
            stop.offset = std::clamp(parseCoord(attr(st, "offset").value_or("0"), 0), 0.0f, 1.0f);
            if (!g.stops.empty()) stop.offset = std::max(stop.offset, g.stops.back().offset);
            std::string style = attr(st, "style").value_or("");
            std::string colStr = styleProp(style, "stop-color")
                                     .value_or(attr(st, "stop-color").value_or("black"));
            auto parsed = parseColor(colStr);
            if (!parsed) note(notes, "colour " + colStr);
            RGBA c = parsed.value_or(RGBA{0,0,0,1});
            std::string opStr = styleProp(style, "stop-opacity")
                                     .value_or(attr(st, "stop-opacity").value_or("1"));
            stop.color = {byteOf(c.r), byteOf(c.g), byteOf(c.b), byteOf(toFloat(opStr, 1.0f))};
            g.stops.push_back(stop);
            sp = se;
        }
        grads.push_back(std::move(g));
        pos = blockEnd + 1;
    }
    return grads;
}

// What a fill or a stroke is painted with. box: the shape's, in its own units.
std::optional<raster::Paint> resolvePaint(const std::string& spec, const std::vector<Gradient>& grads,
                                          const Matrix& ctm, const std::array<float, 4>& box, float opacity,
                                          Notes* notes) {
    if (spec.empty() || spec == "none" || spec == "transparent" || opacity <= 0) return std::nullopt;
    raster::Paint p;
    p.opacity = std::min(opacity, 1.0f);
    if (spec.rfind("url(", 0) == 0) {
        size_t h = spec.find('#');
        size_t e = h == std::string::npos ? h : spec.find(')', h);
        if (e == std::string::npos) return std::nullopt;
        std::string id = spec.substr(h+1, e-h-1);
        while (!id.empty() && (id.back() == '"' || id.back() == '\'' || id.back() == ' ')) id.pop_back();
        for (const auto& g : grads) {
            if (g.id != id) continue;
            if (g.stops.empty()) return std::nullopt;
            if (g.stops.size() == 1) { p.color = g.stops[0].color; return p; }
            auto paint = std::make_shared<raster::GradientPaint>();
            paint->x1 = g.x1; paint->y1 = g.y1; paint->x2 = g.x2; paint->y2 = g.y2;
            // SVG mixes two stops' colours and their opacities apart; the rasterizer
            // mixes them already multiplied (as CSS does), which darkens or lightens
            // the way between an opaque stop and a see-through one. So the way
            // between two such stops is laid out in steps mixed SVG's way.
            for (size_t k = 0; k < g.stops.size(); ++k) {
                if (k > 0) {
                    const raster::ColorStop& from = g.stops[k - 1];
                    const raster::ColorStop& to = g.stops[k];
                    const bool same_colour = from.color.r == to.color.r && from.color.g == to.color.g && from.color.b == to.color.b;
                    if (from.color.a != to.color.a && !same_colour && to.offset > from.offset) {
                        constexpr int kSteps = 16;
                        for (int n = 1; n < kSteps; ++n) {
                            const float t = static_cast<float>(n) / kSteps;
                            auto mix = [t](uint8_t x, uint8_t y) { return static_cast<uint8_t>(x + (y - x) * t + 0.5f); };
                            paint->stops.push_back({from.offset + (to.offset - from.offset) * t,
                                                    {mix(from.color.r, to.color.r), mix(from.color.g, to.color.g),
                                                     mix(from.color.b, to.color.b), mix(from.color.a, to.color.a)}});
                        }
                    }
                }
                paint->stops.push_back(g.stops[k]);
            }
            Matrix m = ctm;
            if (!g.user_space) {
                if (box[2] <= 0 || box[3] <= 0) return std::nullopt;   // (as SVG has it: nothing)
                m = m.after(Matrix{box[2], 0, 0, box[3], box[0], box[1]});
            }
            paint->to_canvas = m.after(g.transform);
            p.gradient = std::move(paint);
            return p;
        }
        note(notes, "paint " + spec);
        return std::nullopt;
    }
    auto c = parseColor(spec);
    if (!c) { note(notes, "colour " + spec); return std::nullopt; }
    p.color = {byteOf(c->r), byteOf(c->g), byteOf(c->b), byteOf(c->a)};
    return p;
}

// ── The document ──────────────────────────────────────────────────────────────
// What a shape takes from the groups around it unless it says otherwise.
struct Style {
    std::string fill{"black"}, stroke;
    float fill_opacity{1}, stroke_opacity{1}, stroke_width{1}, miter{4};
    float opacity{1};   // (not inherited in SVG: a group's is multiplied into its shapes' here)
    uint8_t cap{0}, join{0};
    bool even_odd{false};
    Matrix ctm;
};

// A length: a number, or a share of `whole`.
float lengthOf(const std::optional<std::string>& s, float whole, float def = 0) {
    if (!s || s->empty()) return def;
    if (s->back() == '%') return toFloat(s->substr(0, s->size() - 1)) / 100.0f * whole;
    return toFloat(*s, def);
}

// The end of the tag that starts at `lt`: its '>', not one inside a quoted value.
size_t tagEnd(std::string_view svg, size_t lt) {
    char quote = 0;
    for (size_t i = lt; i < svg.size(); ++i) {
        const char c = svg[i];
        if (quote) { if (c == quote) quote = 0; }
        else if (c == '"' || c == '\'') quote = c;
        else if (c == '>') return i;
    }
    return std::string_view::npos;
}

// Reads the element's own presentation into `s` (which starts as its parent's).
void applyStyle(std::string_view tag, Style& s, Notes* notes) {
    const std::string style = attr(tag, "style").value_or("");
    auto prop = [&](std::string_view name) -> std::optional<std::string> {
        if (auto v = styleProp(style, name)) return v;
        return attr(tag, name);
    };
    if (auto v = prop("fill")) s.fill = *v;
    if (auto v = prop("stroke")) s.stroke = *v;
    if (auto v = prop("fill-opacity")) s.fill_opacity = std::clamp(parseCoord(*v, 1), 0.0f, 1.0f);
    if (auto v = prop("stroke-opacity")) s.stroke_opacity = std::clamp(parseCoord(*v, 1), 0.0f, 1.0f);
    if (auto v = prop("stroke-width")) s.stroke_width = toFloat(*v, 1);
    if (auto v = prop("stroke-miterlimit")) s.miter = toFloat(*v, 4);
    if (auto v = prop("stroke-linecap")) s.cap = *v == "round" ? 1 : *v == "square" ? 2 : 0;
    if (auto v = prop("stroke-linejoin")) s.join = *v == "round" ? 1 : *v == "bevel" ? 2 : 0;
    if (auto v = prop("fill-rule")) s.even_odd = *v == "evenodd";
    if (auto v = prop("opacity")) s.opacity *= std::clamp(parseCoord(*v, 1), 0.0f, 1.0f);
    if (auto v = attr(tag, "transform")) s.ctm = s.ctm.after(parseTransform(*v, notes));
    for (std::string_view name : {"clip-path", "mask", "filter", "stroke-dasharray", "class", "marker-end", "marker-start"})
        if (auto v = prop(name); v && *v != "none") note(notes, std::string(name));
}

constexpr std::array<std::string_view, 6> kShapes{"rect", "path", "circle", "ellipse", "line", "polyline"};
// Read elsewhere, or nothing to draw: their contents are passed over.
constexpr std::array<std::string_view, 5> kPassed{"defs", "linearGradient", "title", "desc", "metadata"};

void draw(std::string_view svg, uint32_t target_w, uint32_t target_h, raster::Canvas& cv, Notes* notes) {
    // The root: what is shown (viewBox, else its width and height, else 100 a side:
    // our assets' way), fitted whole into the target and centred, as SVG does unless
    // preserveAspectRatio="none".
    size_t root = svg.find("<svg");
    if (root == std::string_view::npos) return;
    size_t rootEnd = tagEnd(svg, root);
    if (rootEnd == std::string_view::npos) return;
    std::string_view rootTag = svg.substr(root, rootEnd - root);
    float vbx = 0, vby = 0, vbw = 100, vbh = 100;
    bool boxed = false;
    if (auto vb = attr(rootTag, "viewBox")) {
        NumReader r{*vb, 0}; float a,b,c,d;
        if (r.next(a)&&r.next(b)&&r.next(c)&&r.next(d) && c>0 && d>0) { vbx=a; vby=b; vbw=c; vbh=d; boxed = true; }
    }
    if (!boxed) {
        const auto w = attr(rootTag, "width"), h = attr(rootTag, "height");
        const float fw = w && !w->empty() && w->back() != '%' ? toFloat(*w) : 0;
        const float fh = h && !h->empty() && h->back() != '%' ? toFloat(*h) : 0;
        if (fw > 0 && fh > 0) { vbw = fw; vbh = fh; }
    }
    float sx = target_w / vbw, sy = target_h / vbh;
    Style base;
    if (attr(rootTag, "preserveAspectRatio").value_or("") != "none") {
        const float s = std::min(sx, sy);
        base.ctm = Matrix::translate((target_w - vbw * s) / 2, (target_h - vbh * s) / 2).after(Matrix::scaling(s, s));
    } else {
        base.ctm = Matrix::scaling(sx, sy);
    }
    base.ctm = base.ctm.after(Matrix::translate(-vbx, -vby));
    {
        Matrix kept = base.ctm;
        applyStyle(rootTag, base, notes);
        base.ctm = kept;   // (a transform on the root isn't one of ours to apply)
    }

    const std::vector<Gradient> grads = parseGradients(svg, notes);
    std::vector<Style> stack{base};
    size_t i = rootEnd + 1;
    while (i < svg.size()) {
        size_t lt = svg.find('<', i);
        if (lt == std::string_view::npos) break;
        if (svg.compare(lt, 4, "<!--") == 0) {
            size_t e = svg.find("-->", lt);
            if (e == std::string_view::npos) break;
            i = e + 3; continue;
        }
        size_t gt = tagEnd(svg, lt);
        if (gt == std::string_view::npos) break;
        i = gt + 1;
        if (svg[lt + 1] == '?' || svg[lt + 1] == '!') continue;
        if (svg[lt + 1] == '/') {
            if (svg.compare(lt, 3, "</g") == 0 && stack.size() > 1) stack.pop_back();
            continue;
        }
        size_t ne = lt + 1;
        while (ne < gt && !std::isspace((unsigned char)svg[ne]) && svg[ne] != '/') ++ne;
        const std::string_view name = svg.substr(lt + 1, ne - lt - 1);
        const bool alone = svg[gt - 1] == '/';
        std::string_view tag = svg.substr(lt, gt - lt);

        if (name == "g") {
            Style s = stack.back();
            applyStyle(tag, s, notes);
            if (!alone) stack.push_back(std::move(s));
            continue;
        }
        const bool polygon = name == "polygon";
        if (!polygon && std::find(kShapes.begin(), kShapes.end(), name) == kShapes.end()) {
            if (std::find(kPassed.begin(), kPassed.end(), name) == kPassed.end()) note(notes, "<" + std::string(name) + ">");
            if (!alone) {   // not drawn, and nothing in it either
                size_t e = svg.find("</" + std::string(name), i);
                if (e == std::string_view::npos) break;
                size_t eg = svg.find('>', e);
                if (eg == std::string_view::npos) break;
                i = eg + 1;
            }
            continue;
        }

        Style s = stack.back();
        applyStyle(tag, s, notes);
        const float scale = std::max(s.ctm.scale(), 1e-3f);
        auto num = [&](std::string_view n, float whole) { return lengthOf(attr(tag, n), whole); };
        std::vector<Sub> subs;
        if (name == "rect") {
            const float w = num("width", vbw), h = num("height", vbh);
            const auto rxs = attr(tag, "rx"), rys = attr(tag, "ry");
            const float rx = lengthOf(rxs ? rxs : rys, vbw), ry = lengthOf(rys ? rys : rxs, vbh);
            if (w > 0 && h > 0) subs = closedSubs(raster::roundedRect(num("x", vbw), num("y", vbh), w, h, rx, ry));
        } else if (name == "circle") {
            const float r = num("r", vbw);
            subs = closedSubs(raster::ellipse(num("cx", vbw), num("cy", vbh), r, r, scale));
        } else if (name == "ellipse") {
            subs = closedSubs(raster::ellipse(num("cx", vbw), num("cy", vbh), num("rx", vbw), num("ry", vbh), scale));
        } else if (name == "line") {
            subs.push_back({{{num("x1", vbw), num("y1", vbh)}, {num("x2", vbw), num("y2", vbh)}}, false});
        } else if (name == "polyline" || polygon) {
            Sub sub; sub.closed = polygon;
            const std::string pts = attr(tag, "points").value_or("");
            NumReader r{pts, 0}; float x, y;
            while (r.next(x) && r.next(y)) sub.pts.push_back({x, y});
            if (sub.pts.size() >= 2) subs.push_back(std::move(sub));
        } else {
            const std::string d = attr(tag, "d").value_or("");
            subs = parsePathData(d, scale);
        }
        if (subs.empty()) continue;

        std::array<float, 4> box{0, 0, 0, 0};
        {
            float minx=1e30f, miny=1e30f, maxx=-1e30f, maxy=-1e30f;
            for (const auto& sub : subs) for (const auto& v : sub.pts) {
                minx=std::min(minx,v.x); miny=std::min(miny,v.y);
                maxx=std::max(maxx,v.x); maxy=std::max(maxy,v.y);
            }
            box = {minx, miny, maxx - minx, maxy - miny};
        }
        if (name != "line") {
            if (auto paint = resolvePaint(s.fill, grads, s.ctm, box, s.fill_opacity * s.opacity, notes)) {
                raster::Contours contours;
                for (const auto& sub : subs) if (sub.pts.size() >= 3) contours.push_back(sub.pts);
                cv.fill(raster::transformed(contours, s.ctm), s.even_odd, *paint);
            }
        }
        if (s.stroke_width > 0) {
            if (auto paint = resolvePaint(s.stroke, grads, s.ctm, box, s.stroke_opacity * s.opacity, notes)) {
                const raster::StrokeStyle style{s.stroke_width, s.cap, s.join, s.miter};
                raster::Contours outline;
                for (const auto& sub : subs)
                    for (auto& c : raster::strokeOutline(sub.pts, sub.closed, style, scale)) outline.push_back(std::move(c));
                cv.fill(raster::transformed(outline, s.ctm), false, *paint);
            }
        }
    }
}

} // namespace

std::expected<ImageData, std::error_code>
SvgEngine::decode(std::string_view svg, uint32_t target_w, uint32_t target_h) noexcept {
    try {
        ImageData img;
        img.width_ = target_w;
        img.height_ = target_h;
        if (target_w == 0 || target_h == 0) return img;
        raster::Canvas cv(target_w, target_h);
        draw(svg, target_w, target_h, cv, nullptr);
        img.pixels_ = std::move(cv.toRaster().rgba);   // straight RGBA8; transparent where nothing is
        return img;
    } catch (...) {
        return std::unexpected(std::make_error_code(std::errc::not_enough_memory));
    }
}

std::vector<std::string> SvgEngine::unsupported(std::string_view svg) noexcept {
    try {
        Notes notes;
        raster::Canvas cv(16, 16);
        draw(svg, 16, 16, cv, &notes);
        return notes;
    } catch (...) {
        return {"(could not be read)"};
    }
}

} // namespace fbx::xrender
