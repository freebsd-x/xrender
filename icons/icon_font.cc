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
// `levels`: an icon that shows a value (icons.txt, "@0.5"): where its parts light up.
struct Icon { std::string name, sign; std::vector<std::string> how; double width = kGrid; std::vector<double> levels; };
// An icon at a value below its top level is a glyph of its own, from here: the levels below
// the top of each such icon in turn (iconAt() in the header picks one).
constexpr int kLevelFirst = 0x10FC00;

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

// An icon may be in layers, each in a colour of the theme: "~accent" before the steps
// that are in it (until the next). Before any, a step is in the text's own colour. The
// layers are drawn in the order they're first named, each over those before; what's
// wiped clean (X, x, a cloud's edge) is wiped from all of them.
constexpr int kText = 0xFFFF;                     // COLR's "the text's colour"
constexpr int kMaxLayers = 6;
// The palette's entries are xkit's ThemeRole numbers (theme.h); 17, Soft, is the text's
// colour, fainter. A palette entry's own colour is the dark theme's, for other programs.
struct Role { const char* name; int index; uint32_t argb; };
constexpr Role kRoles[] = {
    {"text", kText, 0}, {"soft", 17, 0x73E6E6F0}, {"surface", 2, 0xFF1C1F2E}, {"accent", 4, 0xFF0A84FF},
    {"border", 6, 0xFF3A3F52}, {"secondary", 7, 0xFF9A9AA6}, {"accent-fill", 8, 0xFF0060DF},
    {"success", 10, 0xFF4CD97F}, {"warning", 11, 0xFFFFC23D}, {"danger", 12, 0xFFFF5C5C},
    {"accent-text", 15, 0xFF409FFF}, {"accent-subtle", 16, 0xFF1B4578},
};
constexpr int kPaletteSize = 18;

struct Drawing {
    std::vector<int> roles;                                     // each layer's
    std::function<std::array<double, kMaxLayers>(P)> at;        // each layer's distance
    [[nodiscard]] Field layer(size_t l) const { return [f = at, l](P p) { return f(p)[l]; }; }
    [[nodiscard]] Field all() const {
        return [f = at, n = roles.size()](P p) { const auto d = f(p); return *std::min_element(d.begin(), d.begin() + static_cast<long>(n)); };
    }
    [[nodiscard]] bool coloured() const { return roles.size() > 1 || roles[0] != kText; }
};

// An icon that shows a value: a step after "@0.5" is lit from 0.5 on; below that, at the
// `lit` asked for, it's drawn in the text's colour, fainter (in a layer of its own).
Drawing drawing(const Icon& icon, double lit = 2.0) {
    struct Step { char op; std::vector<double> n; size_t layer; };
    double at = 0;
    std::vector<Step> steps;
    std::vector<int> roles;
    size_t layer = 0;
    const auto use = [&](int role) {
        const auto it = std::find(roles.begin(), roles.end(), role);
        if (it != roles.end()) return static_cast<size_t>(it - roles.begin());
        if (roles.size() == kMaxLayers) throw std::runtime_error(icon.name + ": more than " + std::to_string(kMaxLayers) + " layers");
        roles.push_back(role);
        return roles.size() - 1;
    };
    for (const auto& t : icon.how) {
        if (t[0] == '@') { at = std::stod(t.substr(1)); continue; }
        if (t[0] == '~') {
            const auto r = std::find_if(std::begin(kRoles), std::end(kRoles), [&](const Role& x) { return t.substr(1) == x.name; });
            if (r == std::end(kRoles)) throw std::runtime_error(icon.name + ": no colour '" + t + "'");
            layer = use(r->index);
            continue;
        }
        if (std::isalpha(static_cast<unsigned char>(t[0]))) {
            if (roles.empty() && at <= lit) layer = use(kText);
            steps.push_back({t[0], {}, at > lit ? use(17) : layer});
        }
        else if (steps.empty()) throw std::runtime_error(icon.name + ": a number first");
        else steps.back().n.push_back(std::stod(t));
    }
    struct Op { size_t layer; bool wipe; std::function<double(P, double)> f; };
    std::vector<Op> todo;
    for (const auto& s : steps) {
        const auto put = [&](std::function<double(P, double)> f) { todo.push_back({s.layer, false, std::move(f)}); };
        const auto wipe = [&](std::function<double(P, double)> f) { todo.push_back({s.layer, true, std::move(f)}); };
        const auto& n = s.n;
        const auto need = [&](size_t k) { if (n.size() != k) throw std::runtime_error(icon.name + ": '" + s.op + "' takes " + std::to_string(k)); };
        std::vector<P> v;
        for (size_t i = 0; i + 1 < n.size(); i += 2) v.push_back({n[i], n[i + 1]});
        const auto line = [&](std::vector<P> w) { put([w](P p, double d) { return std::min(d, along(p, w) - kHalf); }); };
        switch (s.op) {
            case 'P': v.push_back(v.front()); [[fallthrough]];
            case 'p': if (n.size() % 2 || v.size() < 2) need(4); line(v); break;
            case 'F': put([v](P p, double d) { return std::min(d, polygon(p, v) - 0.5 - g_grow); }); break;
            case 'c': need(3); put([n](P p, double d) { return std::min(d, std::abs(dist(p, {n[0], n[1]}) - n[2]) - kHalf); }); break;
            case 'd': need(3); put([n](P p, double d) { return std::min(d, dist(p, {n[0], n[1]}) - n[2] - g_grow); }); break;
            case 'a': need(5); line(arc(n[0], n[1], n[2], n[3], n[4])); break;
            case 'r': need(5); put([n](P p, double d) { return std::min(d, std::abs(box(p, n[0], n[1], n[2], n[3], n[4])) - kHalf); }); break;
            case 'R': need(5); put([n](P p, double d) { return std::min(d, box(p, n[0], n[1], n[2], n[3], n[4]) - g_grow); }); break;
            case 'X': need(4); wipe([n](P p, double d) { return std::max(d, -box(p, n[0], n[1], n[2], n[3], 0)); }); break;
            case 'x': wipe([v](P p, double d) { return std::max(d, 2.4 + g_wipe - along(p, v)); }); break;
            case 'l': need(5); put([n](P p, double d) { return std::min(d, std::abs(segment(p, {n[0], n[1]}, {n[2], n[3]}) - n[4]) - kHalf); }); break;
            case 'h': need(3); put([n](P p, double d) { return std::min(d, std::max(dist(p, {n[0], n[1]}) - n[2], p.x - n[0]) - g_grow); }); break;
            case 'm': need(6); put([n](P p, double d) {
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
                // Its outline first, then the distance to that: inside, the nearest of its puffs'
                // edges isn't the cloud's (a heavy line had bumps where they overlap). From its
                // middle, (12, 14), each direction leaves it once.
                static const std::vector<P> kEdge = [] {
                    const auto puffs = [](P q) {
                        return std::min({dist(q, {7.2, 14}) - 4, dist(q, {12.3, 11}) - 5.2, dist(q, {17, 14.4}) - 3.6, box(q, 7.2, 13, 9.8, 5, 0)});
                    };
                    std::vector<P> v;
                    for (int i = 0; i < 180; ++i) {
                        const double a = i * 2 * std::numbers::pi / 180, c = std::cos(a), s = std::sin(a);
                        double in = 0, out = 12;
                        for (int k = 0; k < 40; ++k) {
                            const double r = (in + out) / 2;
                            (puffs({12 + r * c, 14 + r * s}) < 0 ? in : out) = r;
                        }
                        v.push_back({12 + in * c, 14 + in * s});
                    }
                    return v;
                }();
                const auto cloud = [n](P p) { return n[2] * polygon({(p.x - n[0]) / n[2], (p.y - n[1]) / n[2]}, kEdge); };
                wipe([cloud](P p, double d) { return std::max(d, 1.2 + g_wipe - cloud(p)); });
                put([cloud](P p, double d) { return std::min(d, std::abs(cloud(p)) - kHalf); });
                break;
            }
            default: throw std::runtime_error(icon.name + ": no '" + s.op + "'");
        }
    }
    if (roles.empty()) throw std::runtime_error(icon.name + " draws nothing");
    return {roles, [todo, n = roles.size()](P p) {
        std::array<double, kMaxLayers> d;
        d.fill(1e9);
        for (const auto& o : todo) {
            if (!o.wipe) d[o.layer] = o.f(p, d[o.layer]);
            else for (size_t l = 0; l < n; ++l) d[l] = o.f(p, d[l]);
        }
        return d;
    }};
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
struct Outlines {
    std::vector<std::vector<P>> all;                  // every layer together: the plain glyph
    std::vector<int> roles;
    std::vector<std::vector<std::vector<P>>> layers;  // each layer's, when it's in colour
};
Outlines outlinesOf(const Icon& icon, double lit) {
    const Drawing d = drawing(icon, lit);
    Outlines o{outlines(d.all(), icon.width), d.roles, {}};
    if (d.coloured())
        for (size_t l = 0; l < d.roles.size(); ++l) o.layers.push_back(outlines(d.layer(l), icon.width));
    return o;
}
bool sameMakeUp(const Outlines& a, const Outlines& b) {
    if (shapeOf(a.all) != shapeOf(b.all) || a.layers.size() != b.layers.size()) return false;
    for (size_t l = 0; l < a.layers.size(); ++l)
        if (shapeOf(a.layers[l]) != shapeOf(b.layers[l])) return false;
    return true;
}
Outlines outlinesAtWeight(const Icon& icon, double* kept = nullptr, double lit = 2.0) {
    setWeight(kDrawn);
    const Outlines drawn = outlinesOf(icon, lit);
    const double step = g_weight > kDrawn ? -0.1 : 0.1;
    for (double w = g_weight;; w += step) {
        if (step < 0 ? w < kDrawn + 0.05 : w > kDrawn - 0.05) w = kDrawn;
        setWeight(w);
        Outlines o = outlinesOf(icon, lit);
        if (w == kDrawn || sameMakeUp(o, drawn)) {
            if (kept) *kept = w;
            return o;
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
    const auto glyph = [&](const std::vector<std::vector<P>>& rings, double width) {
        std::vector<std::pair<int, int>> pts;
        std::vector<int> ends;
        for (const auto& r : rings) {
            for (const P& p : r)
                pts.push_back({static_cast<int>(std::lround(p.x * kScale)), static_cast<int>(std::lround(kMiddle + (kGrid / 2 - p.y) * kScale))});
            ends.push_back(static_cast<int>(pts.size()) - 1);
        }
        int x0 = 1 << 20, y0 = 1 << 20, x1 = -(1 << 20), y1 = -(1 << 20);
        for (const auto& [x, y] : pts) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
        if (pts.empty()) x0 = y0 = x1 = y1 = 0;                 // (a layer all wiped away)
        if (!pts.empty()) {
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
        }
        loca.u32(static_cast<uint32_t>(glyf.s.size()));
        hmtx.u16(advance(width)); hmtx.u16(x0);
        most_points = std::max(most_points, static_cast<int>(pts.size()));
        most_rings = std::max(most_rings, static_cast<int>(rings.size()));
    };
    // Each icon's plain glyph (every layer in one), in order: an icon's number is its place.
    // A coloured one's layers come after them all, and COLR says which are whose.
    struct Coloured { int base; std::vector<int> roles; std::vector<std::vector<std::vector<P>>> layers; double width; };
    std::vector<Coloured> coloured;
    for (size_t i = 0; i < icons.size(); ++i) {
        Outlines o = outlinesAtWeight(icons[i]);
        if (o.all.empty()) throw std::runtime_error(icons[i].name + " draws nothing");
        glyph(o.all, icons[i].width);
        if (!o.layers.empty()) coloured.push_back({static_cast<int>(i) + 1, o.roles, std::move(o.layers), icons[i].width});
    }
    // An icon below its top level: lit up to 0, then to each level but the last (at the
    // last it's the icon itself).
    int variants = 0;
    for (const auto& icon : icons)
        for (size_t k = 0; k < icon.levels.size(); ++k) {
            Outlines o = outlinesAtWeight(icon, nullptr, k == 0 ? 0.0 : icon.levels[k - 1]);
            glyph(o.all, icon.width);
            const int id = static_cast<int>(icons.size()) + 1 + variants++;
            if (!o.layers.empty()) coloured.push_back({id, o.roles, std::move(o.layers), icon.width});
        }
    Bytes colr_base, colr_layers;
    int next = static_cast<int>(icons.size()) + 1 + variants, layer_count = 0;
    for (const auto& c : coloured) {
        colr_base.u16(c.base); colr_base.u16(layer_count); colr_base.u16(static_cast<int>(c.layers.size()));
        for (size_t l = 0; l < c.layers.size(); ++l) {
            glyph(c.layers[l], c.width);
            colr_layers.u16(next++); colr_layers.u16(c.roles[l]);
            ++layer_count;
        }
    }
    Bytes colr, cpal;
    colr.u16(0); colr.u16(static_cast<int>(coloured.size())); colr.u32(14); colr.u32(14 + static_cast<uint32_t>(colr_base.s.size()));
    colr.u16(layer_count);
    colr.s += colr_base.s + colr_layers.s;
    cpal.u16(0); cpal.u16(kPaletteSize); cpal.u16(1); cpal.u16(kPaletteSize); cpal.u32(14); cpal.u16(0);
    for (int e = 0; e < kPaletteSize; ++e) {
        uint32_t argb = 0xFF808080;
        for (const Role& r : kRoles) if (r.index == e) argb = r.argb;
        cpal.u8(static_cast<int>(argb & 0xFF)); cpal.u8(static_cast<int>(argb >> 8 & 0xFF)); cpal.u8(static_cast<int>(argb >> 16 & 0xFF)); cpal.u8(static_cast<int>(argb >> 24));
    }
    const int count = next;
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
    const int groups = variants ? 2 : 1;
    cmap.u16(0); cmap.u16(1); cmap.u16(3); cmap.u16(10); cmap.u32(12);
    cmap.u16(12); cmap.u16(0); cmap.u32(16 + 12 * static_cast<uint32_t>(groups)); cmap.u32(0); cmap.u32(static_cast<uint32_t>(groups));
    cmap.u32(kFirst); cmap.u32(static_cast<uint32_t>(kFirst + static_cast<int>(icons.size()) - 1)); cmap.u32(1);
    if (variants) { cmap.u32(kLevelFirst); cmap.u32(static_cast<uint32_t>(kLevelFirst + variants - 1)); cmap.u32(static_cast<uint32_t>(icons.size()) + 1); }
    const std::string family = "FreeBSD-X Icons";
    name.u16(0); name.u16(2); name.u16(6 + 24);
    for (int i = 0; i < 2; ++i) { name.u16(3); name.u16(1); name.u16(0x409); name.u16(i ? 4 : 1); name.u16(static_cast<int>(family.size()) * 2); name.u16(0); }
    for (const char c : family) name.u16(c);
    post.u32(0x00030000); for (int i = 0; i < 7; ++i) post.u32(0);
    os2.u16(4); os2.u16(advance(kGrid)); os2.u16(400); os2.u16(5); os2.u16(0);
    os2.s.resize(68); os2.u16(kEm); os2.u16(-kEm / 4); os2.u16(0); os2.u16(kEm); os2.u16(kEm / 4); os2.s.resize(96);
    std::vector<std::pair<std::string, std::string>> tables{{"COLR", colr.s}, {"CPAL", cpal.s}, {"OS/2", os2.s}, {"cmap", cmap.s}, {"glyf", glyf.s}, {"head", head.s}, {"hhea", hhea.s},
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
        Icon i{l.substr(0, a), l.substr(a + 3, b - a - 3), {}, kGrid, {}};
        if (i.name.ends_with('*')) { i.name.pop_back(); i.width = 14; }
        std::istringstream words(l.substr(b + 3));
        for (std::string w; words >> w;) {
            i.how.push_back(w);
            if (w[0] == '@' && std::stod(w.substr(1)) > 0) i.levels.push_back(std::stod(w.substr(1)));
        }
        std::sort(i.levels.begin(), i.levels.end());
        i.levels.erase(std::unique(i.levels.begin(), i.levels.end()), i.levels.end());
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
    o << "};\n\n";
    // The icons that show a value: each level's glyph below the top, its sign the icon's.
    o << "// An icon at a level below its top (U+10FC00 on), and its icon's sign.\n"
         "inline constexpr IconName kIconLevels[] = {\n";
    int v = 0;
    std::ostringstream at;
    for (size_t i = 0; i < icons.size(); ++i) {
        if (icons[i].levels.empty()) continue;
        std::snprintf(code, sizeof(code), "%08X", static_cast<unsigned>(kFirst + i));
        at << "    if (icon == \"\\U" << code << "\") {   // " << icons[i].name << "\n";
        for (size_t k = 0; k < icons[i].levels.size(); ++k) {
            char lv[16];
            std::snprintf(lv, sizeof(lv), "%08X", static_cast<unsigned>(kLevelFirst + v++));
            o << "    {\"\\U" << lv << "\", \"" << icons[i].name << "\", \"" << icons[i].sign << "\"},\n";
            at << "        if (value < " << icons[i].levels[k] << ") return \"\\U" << lv << "\";\n";
        }
        at << "    }\n";
    }
    if (v == 0) o << "    {\"\", \"\", \"\"},\n";
    o << "};\n\n"
         "// An icon that shows a value (0 to 1: Wi-Fi's strength, the volume, the battery) at that\n"
         "// value: its parts lit up to there, the rest fainter. Any other icon is as it is.\n"
         "[[nodiscard]] inline std::string iconAt(std::string_view icon, double value) {\n"
      << at.str()
      << "    return std::string(icon);\n"
         "}\n\n"
         "// Text with its icons' signs in their places.\n"
         "[[nodiscard]] inline std::string withSigns(std::string_view text) {\n"
         "    std::string out;\n"
         "    for (size_t i = 0; i < text.size();) {\n"
         "        // U+10F800..U+10FFFF: F4 8F A0..BF 80..BF\n"
         "        if (i + 3 < text.size() && text[i] == '\\xF4' && text[i + 1] == '\\x8F') {\n"
         "            const size_t n = (static_cast<unsigned char>(text[i + 2]) - 0xA0u) * 64u + (static_cast<unsigned char>(text[i + 3]) - 0x80u);\n"
         "            if (n < sizeof(kIcons) / sizeof(kIcons[0])) { out += kIcons[n].sign; i += 4; continue; }\n"
         "            if (n >= 1024 && n - 1024 < sizeof(kIconLevels) / sizeof(kIconLevels[0])) { out += kIconLevels[n - 1024].sign; i += 4; continue; }\n"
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
                    const Shape sh = shapeOf(outlines(drawing(icon).all(), icon.width));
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
