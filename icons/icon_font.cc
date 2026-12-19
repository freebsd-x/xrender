// Makes the icon font from icons.txt: each icon's shape as a distance field, its outline
// followed, and a TrueType font of them, as bytes for font_manager.cc to take in.
//   icon_font icons.txt out.inc | --header icons.txt shared/icons.h
// The header names them for the code (ICON_BELL). They're at U+10F800 and on, where
// neither text nor any other icon font is.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr int kFirst = 0x10F800;
constexpr double kGrid = 24;
// A weight: half a line's width (--weight=, the whole width: 1.6 was the only one). Lines
// thicken by it; what's filled grows by half as much, so a solid shape doesn't swell; what's
// wiped clean between parts widens with the lines, so the gap stays.
double kHalf = 0.8, g_grow = 0, g_wipe = 0;
void setWeight(double width) {
    kHalf = width / 2;
    g_grow = (kHalf - 0.8) / 2;
    g_wipe = kHalf - 0.8;
}
constexpr int kEm = 1024;
constexpr double kScale = 1.2 * kEm / kGrid;           // an icon is a little bigger than its text
constexpr double kMiddle = 0.36 * kEm;                 // and in the middle of its capitals

struct P { double x, y; };
struct Icon { std::string name, sign; std::vector<std::string> how; double width = kGrid; };

double dist(P a, P b) { return std::hypot(a.x - b.x, a.y - b.y); }
double segment(P p, P a, P b) {
    const double dx = b.x - a.x, dy = b.y - a.y, n = dx * dx + dy * dy;
    const double t = n > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / n, 0.0, 1.0) : 0.0;
    return dist(p, {a.x + t * dx, a.y + t * dy});
}
double along(P p, const std::vector<P>& v) {
    double d = 1e9;
    for (size_t i = 0; i + 1 < v.size(); ++i) d = std::min(d, segment(p, v[i], v[i + 1]));
    return d;
}
double polygon(P p, const std::vector<P>& v) {       // inside is below 0
    bool in = false;
    double d = 1e9;
    for (size_t i = 0, j = v.size() - 1; i < v.size(); j = i++) {
        d = std::min(d, segment(p, v[j], v[i]));
        if ((v[i].y > p.y) != (v[j].y > p.y) && p.x < (v[j].x - v[i].x) * (p.y - v[i].y) / (v[j].y - v[i].y) + v[i].x) in = !in;
    }
    return in ? -d : d;
}
double box(P p, double x, double y, double w, double h, double r) {
    const double qx = std::abs(p.x - x - w / 2) - w / 2 + r, qy = std::abs(p.y - y - h / 2) - h / 2 + r;
    return std::min(std::max(qx, qy), 0.0) + std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) - r;
}
std::vector<P> arc(double x, double y, double r, double from, double to) {
    std::vector<P> v;
    const int n = std::max(2, static_cast<int>(std::abs(to - from) / 4));
    for (int i = 0; i <= n; ++i) {
        const double a = (from + (to - from) * i / n) * std::numbers::pi / 180;
        v.push_back({x + r * std::cos(a), y + r * std::sin(a)});
    }
    return v;
}

// What's drawn so far at a point, and one more step of the drawing.
using Field = std::function<double(P)>;

Field drawing(const Icon& icon) {
    struct Step { char op; std::vector<double> n; };
    std::vector<Step> steps;
    for (const auto& t : icon.how) {
        if (std::isalpha(static_cast<unsigned char>(t[0]))) steps.push_back({t[0], {}});
        else if (steps.empty()) throw std::runtime_error(icon.name + ": a number first");
        else steps.back().n.push_back(std::stod(t));
    }
    std::vector<std::function<double(P, double)>> todo;
    for (const auto& s : steps) {
        const auto& n = s.n;
        const auto need = [&](size_t k) { if (n.size() != k) throw std::runtime_error(icon.name + ": '" + s.op + "' takes " + std::to_string(k)); };
        std::vector<P> v;
        for (size_t i = 0; i + 1 < n.size(); i += 2) v.push_back({n[i], n[i + 1]});
        const auto line = [&](std::vector<P> w) { todo.push_back([w](P p, double d) { return std::min(d, along(p, w) - kHalf); }); };
        switch (s.op) {
            case 'P': v.push_back(v.front()); [[fallthrough]];
            case 'p': if (n.size() % 2 || v.size() < 2) need(4); line(v); break;
            case 'F': todo.push_back([v](P p, double d) { return std::min(d, polygon(p, v) - 0.5 - g_grow); }); break;
            case 'c': need(3); todo.push_back([n](P p, double d) { return std::min(d, std::abs(dist(p, {n[0], n[1]}) - n[2]) - kHalf); }); break;
            case 'd': need(3); todo.push_back([n](P p, double d) { return std::min(d, dist(p, {n[0], n[1]}) - n[2] - g_grow); }); break;
            case 'a': need(5); line(arc(n[0], n[1], n[2], n[3], n[4])); break;
            case 'r': need(5); todo.push_back([n](P p, double d) { return std::min(d, std::abs(box(p, n[0], n[1], n[2], n[3], n[4])) - kHalf); }); break;
            case 'R': need(5); todo.push_back([n](P p, double d) { return std::min(d, box(p, n[0], n[1], n[2], n[3], n[4]) - g_grow); }); break;
            case 'X': need(4); todo.push_back([n](P p, double d) { return std::max(d, -box(p, n[0], n[1], n[2], n[3], 0)); }); break;
            case 'x': todo.push_back([v](P p, double d) { return std::max(d, 2.4 + g_wipe - along(p, v)); }); break;
            case 'l': need(5); todo.push_back([n](P p, double d) { return std::min(d, std::abs(segment(p, {n[0], n[1]}, {n[2], n[3]}) - n[4]) - kHalf); }); break;
            case 'h': need(3); todo.push_back([n](P p, double d) { return std::min(d, std::max(dist(p, {n[0], n[1]}) - n[2], p.x - n[0]) - g_grow); }); break;
            case 'm': need(6); todo.push_back([n](P p, double d) {
                return std::min(d, std::abs(std::max(dist(p, {n[0], n[1]}) - n[2], n[5] - dist(p, {n[3], n[4]}))) - kHalf); }); break;
            case 'b': {
                need(8);
                std::vector<P> w;
                for (int i = 0; i <= 24; ++i) {
                    const double t = i / 24.0, u = 1 - t, a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, e = t * t * t;
                    w.push_back({a * n[0] + b * n[2] + c * n[4] + e * n[6], a * n[1] + b * n[3] + c * n[5] + e * n[7]});
                }
                line(w);
                break;
            }
            case 'y': case 'v': {
                need(6);
                for (int i = 0; i < static_cast<int>(n[4]); ++i) {
                    const double a = (n[5] + 360.0 * i / n[4]) * std::numbers::pi / 180, c = std::cos(a), q = std::sin(a);
                    const auto at = [&](double r, double side) { return P{n[0] + r * c - side * q, n[1] + r * q + side * c}; };
                    if (s.op == 'y') line({at(n[2], 0), at(n[3], 0)});
                    else line({at(n[2] + n[3] * 0.75, n[3] * 0.75), at(n[2], 0), at(n[2] + n[3] * 0.75, -n[3] * 0.75)});
                }
                break;
            }
            case 'k': {
                need(3);
                todo.push_back([n](P p, double d) {
                    const P q{(p.x - n[0]) / n[2], (p.y - n[1]) / n[2]};
                    double u = std::min({dist(q, {7.2, 14}) - 4, dist(q, {12.3, 11}) - 5.2, dist(q, {17, 14.4}) - 3.6, box(q, 7.2, 13, 9.8, 5, 0)});
                    u *= n[2];
                    return std::min(std::max(d, 1.2 + g_wipe - u), std::abs(u) - kHalf);
                });
                break;
            }
            default: throw std::runtime_error(icon.name + ": no '" + s.op + "'");
        }
    }
    return [todo](P p) {
        double d = 1e9;
        for (const auto& f : todo) d = f(p, d);
        return d;
    };
}

// The outlines where the field is 0, the inside always on the same side (so that holes
// turn the other way), with no more points than it takes.
std::vector<std::vector<P>> outlines(const Field& field, double width) {
    constexpr double kStep = 1.0 / 12;
    const int w = static_cast<int>(width / kStep) + 1, h = static_cast<int>(kGrid / kStep) + 1;
    std::vector<double> f(static_cast<size_t>(w) * h, 1.0);
    for (int y = 1; y + 1 < h; ++y)
        for (int x = 1; x + 1 < w; ++x) {
            const double d = field({x * kStep, y * kStep});
            f[static_cast<size_t>(y) * w + x] = d == 0 ? 1e-9 : d;
        }
    // Where an edge of the raster is crossed; each is named by its place, and leads on to one other.
    std::map<int64_t, P> at;
    std::map<int64_t, int64_t> next;
    const auto value = [&](int x, int y) { return f[static_cast<size_t>(y) * w + x]; };
    const auto cross = [&](int x, int y, bool down) {
        const int64_t id = (static_cast<int64_t>(y) * w + x) * 2 + down;
        const double a = value(x, y), b = down ? value(x, y + 1) : value(x + 1, y), t = a / (a - b);
        at[id] = down ? P{x * kStep, (y + t) * kStep} : P{(x + t) * kStep, y * kStep};
        return id;
    };
    for (int y = 0; y + 1 < h; ++y)
        for (int x = 0; x + 1 < w; ++x) {
            const bool a = value(x, y) < 0, b = value(x + 1, y) < 0, c = value(x + 1, y + 1) < 0, d = value(x, y + 1) < 0;
            const auto top = [&] { return cross(x, y, false); };
            const auto left = [&] { return cross(x, y, true); };
            const auto right = [&] { return cross(x + 1, y, true); };
            const auto bottom = [&] { return cross(x, y + 1, false); };
            switch (a | b << 1 | c << 2 | d << 3) {
                case 1: next[left()] = top(); break;
                case 2: next[top()] = right(); break;
                case 3: next[left()] = right(); break;
                case 4: next[right()] = bottom(); break;
                case 5: next[left()] = top(); next[right()] = bottom(); break;
                case 6: next[top()] = bottom(); break;
                case 7: next[left()] = bottom(); break;
                case 8: next[bottom()] = left(); break;
                case 9: next[bottom()] = top(); break;
                case 10: next[top()] = right(); next[bottom()] = left(); break;
                case 11: next[bottom()] = right(); break;
                case 12: next[right()] = left(); break;
                case 13: next[right()] = top(); break;
                case 14: next[top()] = left(); break;
                default: break;
            }
        }
    std::vector<std::vector<P>> out;
    while (!next.empty()) {
        std::vector<P> ring;
        for (int64_t id = next.begin()->first;;) {
            const auto it = next.find(id);
            if (it == next.end()) break;
            ring.push_back(at[id]);
            id = it->second;
            next.erase(it);
        }
        // Douglas-Peucker, from two points that stay.
        std::vector<char> keep(ring.size(), 0);
        const std::function<void(size_t, size_t)> thin = [&](size_t a, size_t b) {
            double most = 0.012;
            size_t which = 0;
            for (size_t i = a + 1; i < b; ++i)
                if (const double d = segment(ring[i], ring[a], ring[b]); d > most) { most = d; which = i; }
            if (!which) return;
            keep[which] = 1;
            thin(a, which);
            thin(which, b);
        };
        if (ring.size() < 4) continue;
        size_t far = 0;
        for (size_t i = 0; i < ring.size(); ++i) if (dist(ring[i], ring[0]) > dist(ring[far], ring[0])) far = i;
        keep[0] = keep[far] = keep.back() = 1;
        thin(0, far);
        thin(far, ring.size() - 1);
        std::vector<P> thinned;
        for (size_t i = 0; i < ring.size(); ++i) if (keep[i]) thinned.push_back(ring[i]);
        if (thinned.size() > 2) out.push_back(std::move(thinned));
    }
    return out;
}

// An icon's make-up: how many outlines it has, and how many of them are holes. A heavier
// line that closes a hole or joins two parts changes it.
struct Shape { size_t rings = 0, holes = 0; bool operator==(const Shape&) const = default; };
Shape shapeOf(const std::vector<std::vector<P>>& rings) {
    // (One too small to see, 0.6 of a square of the grid, isn't there: slivers where two
    // parts meet come and go, and a hole that small has closed.)
    Shape s;
    for (const auto& r : rings) {
        double area = 0;
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) area += (r[j].x - r[i].x) * (r[j].y + r[i].y);
        if (std::abs(area) / 2 < 0.6) continue;
        ++s.rings;
        if (area > 0) ++s.holes;
    }
    return s;
}

// The icons were drawn for a line of 1.6. At another weight each keeps the make-up it has
// there: where it wouldn't (the globe's panes filling in, the rain joining its cloud), its
// own line stops short, a tenth at a time. `kept` gets the width each ended with.
double g_weight = 1.6;
constexpr double kDrawn = 1.6;
std::vector<std::vector<P>> outlinesAtWeight(const Icon& icon, double* kept = nullptr) {
    setWeight(kDrawn);
    const Shape drawn = shapeOf(outlines(drawing(icon), icon.width));
    const double step = g_weight > kDrawn ? -0.1 : 0.1;
    for (double w = g_weight;; w += step) {
        if (step < 0 ? w < kDrawn + 0.05 : w > kDrawn - 0.05) w = kDrawn;
        setWeight(w);
        auto rings = outlines(drawing(icon), icon.width);
        if (w == kDrawn || shapeOf(rings) == drawn) {
            if (kept) *kept = w;
            return rings;
        }
    }
}

// ── The font ────────────────────────────────────────────────────────────────────

struct Bytes {
    std::string s;
    void u8(int v) { s += static_cast<char>(v & 0xFF); }
    void u16(int v) { u8(v >> 8); u8(v); }
    void u32(uint32_t v) { u16(static_cast<int>(v >> 16)); u16(static_cast<int>(v & 0xFFFF)); }
    void pad() { while (s.size() % 4) u8(0); }
};

std::string font(const std::vector<Icon>& icons) {
    Bytes glyf, loca, hmtx;
    const auto advance = [](double w) { return static_cast<int>(std::lround(w * kScale)); };
    loca.u32(0);
    hmtx.u16(kEm); hmtx.u16(0);                        // .notdef: nothing
    loca.u32(0);
    int most_points = 0, most_rings = 0;
    for (const auto& icon : icons) {
        const auto rings = outlinesAtWeight(icon);
        if (rings.empty()) throw std::runtime_error(icon.name + " draws nothing");
        std::vector<std::pair<int, int>> pts;
        std::vector<int> ends;
        for (const auto& r : rings) {
            for (const P& p : r)
                pts.push_back({static_cast<int>(std::lround(p.x * kScale)), static_cast<int>(std::lround(kMiddle + (kGrid / 2 - p.y) * kScale))});
            ends.push_back(static_cast<int>(pts.size()) - 1);
        }
        int x0 = 1 << 20, y0 = 1 << 20, x1 = -(1 << 20), y1 = -(1 << 20);
        for (const auto& [x, y] : pts) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
        glyf.u16(static_cast<int>(rings.size()));
        for (const int v : {x0, y0, x1, y1}) glyf.u16(v);
        for (const int e : ends) glyf.u16(e);
        glyf.u16(0);
        Bytes flags, xs, ys;
        int px = 0, py = 0;
        for (const auto& [x, y] : pts) {
            int flag = 1;                              // on the curve: they're all corners
            const auto delta = [&](int d, int brief, int same, Bytes& to) {
                if (d == 0) flag |= same;
                else if (std::abs(d) < 256) { flag |= brief | (d > 0 ? same : 0); to.u8(std::abs(d)); }
                else to.u16(d);
            };
            delta(x - px, 2, 16, xs);
            delta(y - py, 4, 32, ys);
            flags.u8(flag);
            px = x; py = y;
        }
        glyf.s += flags.s + xs.s + ys.s;
        glyf.pad();
        loca.u32(static_cast<uint32_t>(glyf.s.size()));
        hmtx.u16(advance(icon.width)); hmtx.u16(x0);
        most_points = std::max(most_points, static_cast<int>(pts.size()));
        most_rings = std::max(most_rings, static_cast<int>(rings.size()));
    }
    const int count = static_cast<int>(icons.size()) + 1;
    Bytes head, hhea, maxp, cmap, name, post, os2;
    head.u32(0x00010000); head.u32(0x00010000); head.u32(0); head.u32(0x5F0F3CF5);
    head.u16(3); head.u16(kEm); for (int i = 0; i < 4; ++i) head.u32(0);
    head.u16(0); head.u16(-kEm / 2); head.u16(advance(kGrid)); head.u16(kEm * 5 / 4);
    head.u16(0); head.u16(8); head.u16(2); head.u16(1); head.u16(0);
    hhea.u32(0x00010000); hhea.u16(kEm); hhea.u16(-kEm / 4); hhea.u16(0); hhea.u16(advance(kGrid));
    for (int i = 0; i < 11; ++i) hhea.u16(i == 3 ? 1 : 0);
    hhea.u16(0); hhea.u16(count);
    hhea.s.resize(34); hhea.u16(count);
    maxp.u32(0x00010000); maxp.u16(count); maxp.u16(most_points); maxp.u16(most_rings);
    for (int i = 0; i < 11; ++i) maxp.u16(i == 2 ? 1 : 0);
    cmap.u16(0); cmap.u16(1); cmap.u16(3); cmap.u16(10); cmap.u32(12);
    cmap.u16(12); cmap.u16(0); cmap.u32(28); cmap.u32(0); cmap.u32(1);
    cmap.u32(kFirst); cmap.u32(static_cast<uint32_t>(kFirst + count - 2)); cmap.u32(1);
    const std::string family = "FreeBSD-X Icons";
    name.u16(0); name.u16(2); name.u16(6 + 24);
    for (int i = 0; i < 2; ++i) { name.u16(3); name.u16(1); name.u16(0x409); name.u16(i ? 4 : 1); name.u16(static_cast<int>(family.size()) * 2); name.u16(0); }
    for (const char c : family) name.u16(c);
    post.u32(0x00030000); for (int i = 0; i < 7; ++i) post.u32(0);
    os2.u16(4); os2.u16(advance(kGrid)); os2.u16(400); os2.u16(5); os2.u16(0);
    os2.s.resize(68); os2.u16(kEm); os2.u16(-kEm / 4); os2.u16(0); os2.u16(kEm); os2.u16(kEm / 4); os2.s.resize(96);
    std::vector<std::pair<std::string, std::string>> tables{{"OS/2", os2.s}, {"cmap", cmap.s}, {"glyf", glyf.s}, {"head", head.s}, {"hhea", hhea.s},
        {"hmtx", hmtx.s}, {"loca", loca.s}, {"maxp", maxp.s}, {"name", name.s}, {"post", post.s}};
    Bytes out, body;
    out.u32(0x00010000); out.u16(static_cast<int>(tables.size())); out.u16(128); out.u16(3); out.u16(static_cast<int>(tables.size()) * 16 - 128);
    const size_t start = 12 + tables.size() * 16;
    for (const auto& [tag, data] : tables) {
        uint32_t sum = 0;
        for (size_t i = 0; i < data.size(); ++i) sum += static_cast<uint32_t>(static_cast<unsigned char>(data[i])) << (24 - 8 * (i % 4));
        out.s += tag;
        out.u32(sum); out.u32(static_cast<uint32_t>(start + body.s.size())); out.u32(static_cast<uint32_t>(data.size()));
        body.s += data;
        body.pad();
    }
    return out.s + body.s;
}

std::vector<Icon> read(const char* path) {
    std::ifstream f(path);
    if (!f) throw std::runtime_error(std::string("can't read ") + path);
    std::vector<Icon> icons;
    for (std::string l; std::getline(f, l);) {
        if (l.empty() || l[0] == '#') continue;
        // (A sign may have a '|' in it: "|◀".)
        const size_t a = l.find(" | "), b = l.rfind(" | ");
        if (a == l.npos || a == b) throw std::runtime_error("what's this: " + l);
        Icon i{l.substr(0, a), l.substr(a + 3, b - a - 3), {}};
        if (i.name.ends_with('*')) { i.name.pop_back(); i.width = 14; }
        std::istringstream words(l.substr(b + 3));
        for (std::string w; words >> w;) i.how.push_back(w);
        icons.push_back(std::move(i));
    }
    return icons;
}

void header(const std::vector<Icon>& icons, std::ostream& o) {
    o << "#pragma once\n"
         "// FreeBSD-X's own icons, as text: ICON_BELL \" Alerts\". They're drawn from a font built\n"
         "// into xrender, so they look the same with any fonts installed, or none.\n"
         "// Made from sdk/xrender/icons/icons.txt:  icon_font --header icons.txt icons.h\n"
         "#include <cstdint>\n#include <string>\n#include <string_view>\n\n";
    char code[16];
    for (size_t i = 0; i < icons.size(); ++i) {
        std::string n = "ICON_" + icons[i].name;
        for (char& c : n) c = c == '-' ? '_' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        std::snprintf(code, sizeof(code), "%08X", static_cast<unsigned>(kFirst + i));
        o << "#define " << n << std::string(n.size() < 26 ? 26 - n.size() : 1, ' ') << "\"\\U" << code << "\"\n";
    }
    o << "\nnamespace fbx::shared {\n\n"
         "// `sign`: the character it's drawn instead of, for where there's only text to show or say.\n"
         "struct IconName { const char* icon; const char* name; const char* sign; };\n"
         "inline constexpr IconName kIcons[] = {\n";
    for (size_t i = 0; i < icons.size(); ++i) {
        std::snprintf(code, sizeof(code), "%08X", static_cast<unsigned>(kFirst + i));
        o << "    {\"\\U" << code << "\", \"" << icons[i].name << "\", \"" << icons[i].sign << "\"},\n";
    }
    o << "};\n\n"
         "// Text with its icons' signs in their places.\n"
         "[[nodiscard]] inline std::string withSigns(std::string_view text) {\n"
         "    std::string out;\n"
         "    for (size_t i = 0; i < text.size();) {\n"
         "        // U+10F800..U+10FBFF: F4 8F A0..AF 80..BF\n"
         "        if (i + 3 < text.size() && text[i] == '\\xF4' && text[i + 1] == '\\x8F') {\n"
         "            const size_t n = (static_cast<unsigned char>(text[i + 2]) - 0xA0u) * 64u + (static_cast<unsigned char>(text[i + 3]) - 0x80u);\n"
         "            if (n < sizeof(kIcons) / sizeof(kIcons[0])) { out += kIcons[n].sign; i += 4; continue; }\n"
         "        }\n"
         "        out += text[i++];\n"
         "    }\n"
         "    return out;\n"
         "}\n\n"
         "}  // namespace fbx::shared\n";
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 4 && std::string(argv[1]) == "--header") {
            std::ofstream o(argv[3]);
            header(read(argv[2]), o);
            return o.good() ? 0 : 1;
        }
        if (argc == 4 && std::string(argv[1]).starts_with("--weight=")) {   // the line's width, in the grid's units
            const double w = std::stod(std::string(argv[1]).substr(9));
            if (!(w >= 0.8 && w <= 4.0)) { std::fprintf(stderr, "icon_font: a weight from 0.8 to 4\n"); return 2; }
            g_weight = w;
            ++argv;
            --argc;
        }
        if (argc == 4 && std::string(argv[1]) == "--shapes") {    // one icon's make-up at each width
            for (const auto& icon : read(argv[2])) {
                if (icon.name != argv[3]) continue;
                for (double w = 1.2; w < 3.05; w += 0.1) {
                    setWeight(w);
                    const Shape sh = shapeOf(outlines(drawing(icon), icon.width));
                    std::printf("%.1f:%zu/%zu ", w, sh.rings, sh.holes);
                }
                std::printf("\n");
            }
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--kept") {      // name and the width each icon ends with
            for (const auto& icon : read(argv[2])) {
                double kept = 0;
                outlinesAtWeight(icon, &kept);
                std::printf("%s %.1f\n", icon.name.c_str(), kept);
            }
            return 0;
        }
        if (argc != 3) { std::fprintf(stderr, "icon_font [--weight=1.6] icons.txt out.inc|out.ttf | --header icons.txt icons.h\n"); return 2; }
        const std::string bytes = font(read(argv[1]));
        if (std::string(argv[2]).ends_with(".ttf")) { std::ofstream(argv[2], std::ios::binary) << bytes; return 0; }
        std::ofstream o(argv[2]);
        for (size_t i = 0; i < bytes.size(); ++i) o << static_cast<int>(static_cast<unsigned char>(bytes[i])) << (i % 32 == 31 ? ",\n" : ",");
        return o.good() ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "icon_font: %s\n", e.what());
        return 1;
    }
}
