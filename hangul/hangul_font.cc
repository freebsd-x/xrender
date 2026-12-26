// Makes X Hangul (manifest OWN-FONTS.md, step 3): all 11,172 modern syllables and
// the 51 jamo as typing shows them, built by rule from the jamo in hangul.txt, as a TrueType
// font. Lines of one width, round at the ends and corners, at a weight:
//   hangul_font hangul.txt out.ttf [--weight=300|400|600|700] [--name="X Hangul"]
// Each line of a letter is an outline of its own, and they overlap: the renderers fill
// them by the non-zero rule (FreeType, and the desktop's atlas draws glyphs with it).
// A first version: the syllables are as even as the rules make them, not yet looked at
// one by one.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <tuple>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>

namespace {

// ── The letters ───────────────────────────────────────────────────────────────

struct Step { char kind; std::vector<double> v; };   // p P o, in the 100 x 100 box
using Letter = std::vector<Step>;
std::map<std::string, std::map<char, Letter>> g_letters;   // jamo, where

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

// A line's steps; `q cx cy x y` inside a p or P is a curve, made of short lines here.
Letter parse(const std::string& how) {
    Letter out;
    std::istringstream in(how);
    std::string t;
    while (in >> t) {
        if (t == "p" || t == "P" || t == "o") { out.push_back({t[0], {}}); continue; }
        if (t == "a") {   // an arc: a line of short pieces
            double cx, cy, rx, ry, from, to;
            in >> cx >> cy >> rx >> ry >> from >> to;
            out.push_back({'p', {}});
            const int n = std::max(2, static_cast<int>(std::abs(to - from) / 7.5));
            for (int i = 0; i <= n; ++i) {
                const double d = (from + (to - from) * i / n) * std::numbers::pi / 180;
                out.back().v.push_back(cx + rx * std::cos(d));
                out.back().v.push_back(cy + ry * std::sin(d));
            }
            continue;
        }
        if (t == "q" && !out.empty() && out.back().v.size() >= 2) {
            double cx, cy, x, y;
            in >> cx >> cy >> x >> y;
            auto& v = out.back().v;
            const double x0 = v[v.size() - 2], y0 = v[v.size() - 1];
            for (int i = 1; i <= 10; ++i) {
                const double s = i / 10.0, r = 1 - s;
                v.push_back(r * r * x0 + 2 * r * s * cx + s * s * x);
                v.push_back(r * r * y0 + 2 * r * s * cy + s * s * y);
            }
            continue;
        }
        if (!out.empty()) out.back().v.push_back(std::stod(t));
    }
    return out;
}

bool load(const char* path) {
    std::ifstream f(path);
    if (!f) return false;
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        const size_t a = line.find('|'), b = line.find('|', a + 1);
        if (a == std::string::npos || b == std::string::npos) continue;
        const std::string jamo = trim(line.substr(0, a)), where = trim(line.substr(a + 1, b - a - 1));
        g_letters[jamo][where.empty() ? '*' : where[0]] = parse(line.substr(b + 1));
    }
    return true;
}

// The Latin letters (latin.txt): by code point, their width and lines; the marks of letters
// made of a letter and a mark; the kerning.
struct Latin { uint32_t code; double width; Letter how; uint32_t base = 0; };   // base: a letter with a mark, its letter
std::vector<Latin> g_latin;
struct Kern { uint32_t left, right; double by; };
std::vector<Kern> g_kerns;

std::vector<uint32_t> codesOf(const std::string& s) {
    std::vector<uint32_t> out;
    for (size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const int n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        uint32_t v = n == 1 ? c : n == 2 ? c & 0x1F : n == 3 ? c & 0x0F : c & 0x07;
        for (int k = 1; k < n && i + k < s.size(); ++k) v = v << 6 | (static_cast<unsigned char>(s[i + k]) & 0x3F);
        out.push_back(v);
        i += static_cast<size_t>(n);
    }
    return out;
}

// A mark's steps moved to (dx, dy).
Letter moved(const Letter& l, double dx, double dy) {
    Letter out = l;
    for (Step& st : out) {
        if (st.kind == 'o') { if (st.v.size() >= 2) { st.v[0] += dx; st.v[1] += dy; } continue; }
        for (size_t i = 0; i + 1 < st.v.size(); i += 2) { st.v[i] += dx; st.v[i + 1] += dy; }
    }
    return out;
}

bool haveLatin(uint32_t code) {
    return std::any_of(g_latin.begin(), g_latin.end(), [&](const Latin& l) { return l.code == code; });
}

// (Read twice for X Hangul Mono: its own forms first, then latin.txt for the rest; a letter
// made of a letter and a mark is made from whichever of its letter was read.)
bool loadLatin(const std::string& path) {
    std::ifstream f(path);
    if (!f) return false;
    struct Mark { bool above; Letter how; };
    std::map<std::string, Mark> marks;
    std::vector<std::tuple<uint32_t, uint32_t, std::string>> made;   // letter, base, mark
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || (line[0] == '#' && line.rfind("# | ", 0) != 0)) continue;   // ("# | …" is the sign)
        const size_t a = line.find(" | ");
        if (a == std::string::npos) continue;
        const std::string first = trim(line.substr(0, a));
        const std::string rest = line.substr(a + 3);
        const size_t b = rest.find(" | ");
        const std::string second = trim(b == std::string::npos ? rest : rest.substr(0, b));
        const std::string third = b == std::string::npos ? std::string() : rest.substr(b + 3);
        if (first == "kern") {
            const size_t c = third.find(" | ");
            if (c == std::string::npos) continue;
            const double by = std::stod(third.substr(c + 3));
            for (const uint32_t l : codesOf(second))
                for (const uint32_t r : codesOf(trim(third.substr(0, c)))) g_kerns.push_back({l, r, by});
            continue;
        }
        if (second == "above" || second == "below") { marks[first] = {second == "above", parse(third)}; continue; }
        const auto cps = codesOf(first);
        if (cps.size() != 1) continue;
        if (!second.empty() && second[0] == '=') {
            std::istringstream in(second.substr(1));
            std::string base, mark;
            in >> base >> mark;
            const auto bc = codesOf(base);
            if (bc.size() == 1) made.emplace_back(cps[0], bc[0], mark);
            continue;
        }
        if (!haveLatin(cps[0])) g_latin.push_back({cps[0], std::stod(second), parse(third)});   // (one read first stays)
    }
    // A letter and a mark: the mark about the letter's middle, on its top (x-height, 28, for
    // lower case and ı; 0 for capitals) or its baseline.
    for (const auto& [code, base, mark] : made) {
        if (haveLatin(code)) continue;
        const auto b = std::find_if(g_latin.begin(), g_latin.end(), [&](const Latin& l) { return l.code == base; });
        const auto m = marks.find(mark);
        if (b == g_latin.end() || m == marks.end()) {
            std::fprintf(stderr, "hangul_font: U+%04X: no %s\n", code, b == g_latin.end() ? "base letter" : "such mark");
            continue;
        }
        const bool lower = (base >= 'a' && base <= 'z') || base == 0x131;
        Latin l{code, b->width, b->how, base};
        const Letter put = moved(m->second.how, b->width / 2, m->second.above ? (lower ? 28 : 0) : 100);
        l.how.insert(l.how.end(), put.begin(), put.end());
        g_latin.push_back(std::move(l));
    }
    std::sort(g_latin.begin(), g_latin.end(), [](const Latin& x, const Latin& y) { return x.code < y.code; });
    return true;
}

const Letter* letter(const std::string& jamo, char where) {
    const auto it = g_letters.find(jamo);
    if (it == g_letters.end()) return nullptr;
    if (const auto w = it->second.find(where); w != it->second.end()) return &w->second;
    if (const auto w = it->second.find('*'); w != it->second.end()) return &w->second;
    return nullptr;
}

// ── Outlines ──────────────────────────────────────────────────────────────────

struct Pt { double x, y; bool on; };
using Contour = std::vector<Pt>;

constexpr int kEm = 1000;
// A syllable's advance: 940, or in X Hangul Mono (--mono) 1000, two of its Latin letters' 500.
int g_advance = 940;
bool g_mono = false;
bool g_thin_doubles = false;   // Mono's bold (consonant)
// The syllable's square in the em, y up: its middle on the Latin capitals' (DejaVu's 729 / 2).
// As big as leaves 20 units each side: small text (11-13 px) has room inside a syllable
// for its gaps, and the space between syllables is no more than a letter's.
double g_left = 20, g_right = 920;   // (Mono: the same width, in its 1000: 50 and 950)
constexpr double kTop = 835, kBottom = -105;
double g_half = 36;   // half a line's width (--weight)
double g_length = 0;  // the lines drawn since it was zeroed: their length in the em (for the ink)

// A box in the syllable's 100 x 100, y down.
struct Box { double x0, y0, x1, y1; };

double area(const Contour& c) {
    double a = 0;
    for (size_t i = 0, j = c.size() - 1; i < c.size(); j = i++) a += (c[j].x * c[i].y - c[i].x * c[j].y);
    return a / 2;
}
// TrueType: outer contours clockwise (y up), holes the other way.
void orient(Contour& c, bool hole) {
    if ((area(c) > 0) != hole) std::reverse(c.begin(), c.end());
}

// An arc of a circle (rx, ry: an oval), from angle a to b (radians, y up), as quadratic
// pieces of at most 45 degrees: the end points on the curve, the middles off it.
void arc(Contour& c, double cx, double cy, double rx, double ry, double a, double b) {
    // As few curves as keep it within half a unit of the circle: a sixth of a circle for a line's
    // round end, less for the big ovals (O, ㅇ).
    const double r = std::max(std::abs(rx), std::abs(ry));
    double most = std::numbers::pi / 3;
    while (most > std::numbers::pi / 12) {
        const double c = std::cos(most / 2);
        if (r * ((c + 1 / c) / 2 - 1) <= 0.5) break;
        most -= std::numbers::pi / 36;
    }
    const int n = std::max(1, static_cast<int>(std::ceil(std::abs(b - a) / most - 1e-9)));
    const double step = (b - a) / n, k = 1 / std::cos(step / 2);
    c.push_back({cx + rx * std::cos(a), cy + ry * std::sin(a), true});
    for (int i = 0; i < n; ++i) {
        const double m = a + step * (i + 0.5), e = a + step * (i + 1);
        c.push_back({cx + rx * k * std::cos(m), cy + ry * k * std::sin(m), false});
        c.push_back({cx + rx * std::cos(e), cy + ry * std::sin(e), true});
    }
}

// A line from a to b, its ends round.
Contour stroke(Pt a, Pt b) {
    const double dx = b.x - a.x, dy = b.y - a.y, len = std::hypot(dx, dy);
    Contour c;
    if (len < 1e-6) {   // a dot
        arc(c, a.x, a.y, g_half, g_half, 0, 2 * std::numbers::pi);
        c.pop_back();
        orient(c, false);
        return c;
    }
    const double ang = std::atan2(dy, dx), h = std::numbers::pi / 2;
    arc(c, b.x, b.y, g_half, g_half, ang - h, ang + h);   // round b's end
    arc(c, a.x, a.y, g_half, g_half, ang + h, ang + 3 * h);   // and a's
    orient(c, false);
    return c;
}

// X Hangul Round (--round): where a line turns a corner it bends instead, from this far before
// the corner to as far after (in the em); 0 for the others.
double g_bend = 0;

// A bend's line, along the quadratic a, corner, b: one contour of both its sides, each two
// curves (its ends lie under the round ends of the lines it joins). Where it's too tight to
// have an inner side, the lines it joins cover that, and it's closed along its ends.
void bend(Pt a, Pt corner, Pt b, std::vector<Contour>& out) {
    struct At { Pt p; double tx, ty; };   // a point of it, and the way it goes there
    const auto at = [&](double t) {
        const double u = 1 - t;
        const double dx = u * (corner.x - a.x) + t * (b.x - corner.x), dy = u * (corner.y - a.y) + t * (b.y - corner.y), l = std::hypot(dx, dy);
        return At{{u * u * a.x + 2 * u * t * corner.x + t * t * b.x, u * u * a.y + 2 * u * t * corner.y + t * t * b.y, true}, dx / l, dy / l};
    };
    const At on[3] = {at(0), at(0.5), at(1)};
    const double turn = on[0].tx * on[2].ty - on[0].ty * on[2].tx;   // left (y up) if positive
    const double outer = turn > 0 ? -g_half : g_half;
    const auto off = [](const At& m, double by) { return Pt{m.p.x - m.ty * by, m.p.y + m.tx * by, true}; };
    // Between two points of a side, where their ways meet.
    const auto middle = [&](const At& m, const At& n, double by) {
        const Pt p = off(m, by), q = off(n, by);
        const double k = ((q.x - p.x) * n.ty - (q.y - p.y) * n.tx) / (m.tx * n.ty - m.ty * n.tx);
        return Pt{p.x + k * m.tx, p.y + k * m.ty, false};
    };
    for (int i = 0; i < 8; ++i) g_length += std::hypot(at((i + 1) / 8.0).p.x - at(i / 8.0).p.x, at((i + 1) / 8.0).p.y - at(i / 8.0).p.y);
    // (Tightest in the middle of an even bend: how far its circle's middle is there.)
    const double ex = 2 * (a.x - 2 * corner.x + b.x), ey = 2 * (a.y - 2 * corner.y + b.y), vx = b.x - a.x, vy = b.y - a.y, v = std::hypot(vx, vy);
    const bool tight = v * v * v <= g_half * 1.05 * std::abs(vx * ey - vy * ex);
    Contour c = {off(on[0], outer), middle(on[0], on[1], outer), off(on[1], outer), middle(on[1], on[2], outer), off(on[2], outer)};
    if (tight) {
        c.push_back(on[2].p);
        c.push_back(on[0].p);
    } else {
        for (const Pt& p : {off(on[2], -outer), middle(on[2], on[1], -outer), off(on[1], -outer), middle(on[1], on[0], -outer), off(on[0], -outer)}) c.push_back(p);
    }
    orient(c, false);
    out.push_back(c);
}

// The line through pts with its corners bent (a turn of 30 degrees or more: less is a curve's
// own piece). A right angle bends from g_bend away, a sharper one from nearer, so V and Z keep
// their points; never past 45% of a side.
void bentLine(const std::vector<Pt>& pts, bool closed, std::vector<Contour>& out) {
    const size_t n = pts.size() - (closed ? 1 : 0);   // (closed: the last is the first again)
    std::vector<Pt> in(n), from(n);                    // where the line comes into a corner, and leaves it
    for (size_t i = 0; i < n; ++i) {
        in[i] = from[i] = pts[i];
        if (!closed && (i == 0 || i + 1 == n)) continue;
        const Pt a = pts[(i + n - 1) % n], c = pts[i], b = pts[(i + 1) % n];
        const double la = std::hypot(a.x - c.x, a.y - c.y), lb = std::hypot(b.x - c.x, b.y - c.y);
        if (la < 1e-6 || lb < 1e-6) continue;
        const double cosine = ((a.x - c.x) * (b.x - c.x) + (a.y - c.y) * (b.y - c.y)) / (la * lb);   // of the angle inside
        const double inside = std::acos(std::clamp(cosine, -1.0, 1.0));
        if (std::numbers::pi - inside < std::numbers::pi / 6) continue;
        const double d = std::min({g_bend * std::min(1.0, inside / (std::numbers::pi / 2)), 0.45 * la, 0.45 * lb});
        in[i] = {c.x + (a.x - c.x) * d / la, c.y + (a.y - c.y) * d / la, true};
        from[i] = {c.x + (b.x - c.x) * d / lb, c.y + (b.y - c.y) * d / lb, true};
        bend(in[i], c, from[i], out);
    }
    for (size_t i = 0; i + 1 < n + (closed ? 1 : 0); ++i) {
        const Pt a = from[i], b = in[(i + 1) % n];
        out.push_back(stroke(a, b));
        g_length += std::hypot(b.x - a.x, b.y - a.y);
    }
}

// ── X Hangul Serif (--serif) ──
// The same lines drawn with a broad pen, held level: an oval, wide (upright lines thick) and
// low (level ones thin). Lines end flat; what ends free is finished: in Hangul a beak at an
// upright's top, a rise at a level line's right end and at a corner like ㄱ's, slanting lines
// thinner towards their feet; in Latin feet on the uprights and slants, and small beaks on
// the arms of E, T, L, Z.
bool g_serif = false;
uint32_t g_code = 0;      // the Latin letter being drawn (its base, if it has a mark); 0: Hangul

constexpr double kFoot = 40;   // how far a foot goes out from its stem, at most
struct Pen { double x, y; };   // half its width and height
// A level line is no thinner than kLevel (half of it), whatever the weight and however many lines
// the syllable has: 49 units, 0.64 of a pixel at 13 px. Thinner (41 at Regular, 33 in a syllable
// full of lines) it was half a pixel or less there, and grey. Never so thick that the pen is round.
constexpr double kLevel = 24.5;
Pen pen() { const double x = g_half * 1.08; return {x, std::max(g_half * 0.6, std::min(kLevel, x * 0.85))}; }
// The pen of the jamo being drawn: smaller than pen() where it's crowded (letterPen); x 0: none.
Pen g_letterPen = {0, 0};
Pen penNow() { return g_letterPen.x > 0 ? g_letterPen : pen(); }

// A jamo's pen in a box wb by hb (in the em): in a crowded one (ㅃ, ㅍ, ㅆ) smaller, so that
// white stays between two uprights, two level lines, and the legs of ㅅ. The lines' middles
// keep a pen's half from the box's sides, so the pen and their places are worked out together.
Pen letterPen(const Letter& l, double wb, double hb) {
    std::vector<double> xs, ys;
    double u0 = 1e9, u1 = -1e9;
    bool slants = false;
    for (const Step& s : l) {
        if (s.kind == 'o') continue;
        for (size_t i = 0; i + 3 < s.v.size(); i += 2) {
            const double du = std::abs(s.v[i + 2] - s.v[i]), dv = std::abs(s.v[i + 3] - s.v[i + 1]);
            if (du < 0.01 && dv > 5) xs.push_back(s.v[i]);
            if (dv < 0.01 && du > 5) ys.push_back(s.v[i + 1]);
            if (s.v.size() == 4 && du > 5 && dv > 5) slants = true;
        }
        for (size_t i = 0; i + 1 < s.v.size(); i += 2) u0 = std::min(u0, s.v[i]), u1 = std::max(u1, s.v[i]);
    }
    const auto closest = [](std::vector<double>& v) {
        std::sort(v.begin(), v.end());
        double d = 1e9;
        for (size_t k = 1; k < v.size(); ++k) if (v[k] - v[k - 1] > 1) d = std::min(d, v[k] - v[k - 1]);
        return d / 100;
    };
    const Pen full = pen();
    const double kx = closest(xs), ky = closest(ys), ku = (u1 - u0) / 100;
    double x = full.x, y = full.y;
    if (kx < 1e6) x = std::min(x, kx * wb / (2.7 + 2 * kx));
    if (slants && ku > 0) x = std::min(x, ku * wb / (4.4 + 2 * ku));
    if (ky < 1e6) y = std::min(y, ky * hb / (3 + 2 * ky));
    return {std::max(x, full.x * 0.5), std::max(y, full.y * 0.8)};
}

// From a line's middle to its side, going (tx, ty): where the pen's edge is furthest out.
Pt side(Pen n, double tx, double ty) {
    const double nx = -ty, ny = tx, l = std::hypot(n.x * nx, n.y * ny);
    return {n.x * n.x * nx / l, n.y * n.y * ny / l, true};
}

void shape(Contour c, std::vector<Contour>& out) { orient(c, false); out.push_back(std::move(c)); }

double toSegment(Pt p, Pt a, Pt b) {
    const double dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy;
    const double t = l < 1e-9 ? 0 : std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / l, 0.0, 1.0);
    return std::hypot(p.x - a.x - t * dx, p.y - a.y - t * dy);
}

bool among(const char* set) { return g_code && g_code < 128 && std::string(set).find(static_cast<char>(g_code)) != std::string::npos; }

// What finishes the end `e` of a line that goes `(tx, ty)` out through it (y up). `free`: nothing
// else is there; `corner`: a line of the same stroke turns there. `left`: the letter's left edge.
void finish(Pt e, double tx, double ty, double len, Pen n, bool free, bool corner, double left, std::vector<Contour>& out) {
    const bool upright = std::abs(tx) < 0.12, level = std::abs(ty) < 0.12;
    if (!g_code) {   // Hangul
        if (upright && ty > 0 && free) {
            const double b = std::min(n.x * 1.15, len * 0.16), y = e.y + n.y;
            shape({{e.x - n.x - b, y - b * 0.1, true}, {e.x - n.x * 0.2, y + b * 0.35, true}, {e.x + n.x, y - b * 0.05, true},
                   {e.x + n.x, y - b, true}, {e.x - n.x, y - b * 1.5, true}, {e.x - n.x - b * 0.25, y - b * 0.7, false}}, out);
        } else if (level && tx > 0 && (free || corner)) {
            const double u = std::min(n.x * 1.25, len * 0.2), x = corner ? e.x + n.x : e.x + n.y, y = e.y + n.y;
            if (corner) shape({{x - u * 2.6, y, true}, {x - u * 1.0, y + u * 0.2, false}, {x - u * 0.75, y + u * 0.5, true}, {x + u * 0.15, y - u * 0.1, true}, {x, y - u, true}}, out);
            else shape({{x - u * 2.4, y, true}, {x - u * 1.0, y + u * 0.2, false}, {x - u * 0.75, y + u * 0.5, true}, {x + u * 0.2, y - n.y, true}, {x - u * 0.2, y - 2 * n.y, true}, {x - u * 2.4, y - 2 * n.y, true}}, out);
        }
        return;
    }
    const bool letter = g_code < 128 ? std::isalpha(static_cast<int>(g_code)) != 0 : g_code == 0x131 || (g_code >= 0xC0 && g_code < 0x180);
    const bool capital = letter && g_code < 128 && std::isupper(static_cast<int>(g_code));
    if (!letter && !among("1247")) return;
    const auto on = [&](double y) { return std::abs(e.y - y) < 3; };
    const double reach = std::min(n.x * (upright ? 1.25 : 1.35), kFoot), thick = n.y * 1.9;
    // A foot (or a cap) lying on the line at y: from x0 to x1, thicker in its middle, where the stem is.
    const auto foot = [&](double x0, double x1, double y, double in) {
        shape({{x0, y, true}, {x1, y, true}, {x1, y + in * thick * 0.6, true}, {e.x + n.x, y + in * thick, false}, {e.x + n.x * 0.98, y + in * thick * 2.2, true},
               {e.x - n.x * 0.98, y + in * thick * 2.2, true}, {e.x - n.x, y + in * thick, false}, {x0, y + in * thick * 0.6, true}}, out);
    };
    if (upright && (on(0) || on(700) || on(504) || on(728) || on(-210))) {
        const bool top = ty > 0;
        const double y = e.y + (top ? n.y : -n.y), in = top ? -1 : 1;
        if (!capital && letter && top) {   // a small letter's stem: a flag to the left
            if (free && !among("agq")) shape({{e.x - n.x - reach, y - thick * 1.1, true}, {e.x + n.x, y + thick * 0.5, true}, {e.x + n.x, y - thick * 2, true}, {e.x - n.x, y - thick * 2, true}}, out);
        } else if (free && !(top && among("14"))) {
            const bool tail = !top && among("adu");
            foot(tail ? e.x - n.x : e.x - n.x - reach, e.x + n.x + (tail ? reach * 0.8 : reach), y, in);
        } else if (capital && std::abs(e.x - left) < 3) {
            foot(e.x - n.x - reach, e.x + n.x, y, in);
        }
    } else if (!upright && !level && letter && free && (on(0) || on(700) || on(504))) {
        const bool top = ty > 0;
        const double y = e.y + (top ? n.y : -n.y), r = n.x + reach;
        const double in = top ? -1 : 1;
        shape({{e.x - r, y, true}, {e.x + r, y, true}, {e.x + r, y + in * thick * 0.6, true}, {e.x, y + in * thick * 1.4, true}, {e.x - r, y + in * thick * 0.6, true}}, out);
    } else if (level && free && among("EFTLZz2")) {
        const double h = n.x * 1.9, x = e.x + (tx > 0 ? n.y : -n.y), w = tx > 0 ? -1 : 1;
        if (on(0)) shape({{x, e.y - n.y, true}, {x - w * n.y * 0.8, e.y + h, true}, {x + w * n.y * 0.6, e.y + h, true}, {x + w * n.x * 1.5, e.y + n.y, true}, {x + w * n.x * 1.5, e.y - n.y, true}}, out);
        else if (on(700) || on(504)) shape({{x, e.y + n.y, true}, {x - w * n.y * 0.4, e.y - h, true}, {x + w * n.y * 0.8, e.y - h, true}, {x + w * n.x * 1.5, e.y - n.y, true}, {x + w * n.x * 1.5, e.y + n.y, true}}, out);
    }
}

// All of a letter's lines (each its points in the em, and whether it's closed).
struct Line { std::vector<Pt> pts; bool closed; };
void serifLines(const std::vector<Line>& lines, std::vector<Contour>& out) {
    double left = 1e9;
    for (const Line& l : lines) for (const Pt& p : l.pts) left = std::min(left, p.x);
    const Pen most = penNow();
    for (size_t li = 0; li < lines.size(); ++li) {
        const auto& p = lines[li].pts;
        const size_t segs = p.size() - 1;
        const auto way = [&](size_t i) { const double dx = p[i + 1].x - p[i].x, dy = p[i + 1].y - p[i].y, l = std::max(1e-9, std::hypot(dx, dy)); return Pt{dx / l, dy / l, true}; };
        // Is anything else at this end of the line? (Its own neighbouring piece doesn't count.)
        const auto isFree = [&](bool end) {
            const Pt e = end ? p.back() : p.front();
            for (size_t lj = 0; lj < lines.size(); ++lj)
                for (size_t k = 0; k + 1 < lines[lj].pts.size(); ++k) {
                    if (lj == li && std::min(segs - 1, end ? segs - 1 - k : k) < 6) continue;
                    if (toSegment(e, lines[lj].pts[k], lines[lj].pts[k + 1]) < g_half * 0.8) return false;
                }
            return !lines[li].closed && std::hypot(p.back().x - p.front().x, p.back().y - p.front().y) > 1;
        };
        for (size_t i = 0; i < segs;) {   // a run: up to the next corner
            size_t j = i + 1;
            while (j < segs && way(j - 1).x * way(j).x + way(j - 1).y * way(j).y > 0.87) ++j;
            const Pt first = way(i), last = way(j - 1);
            const bool curve = j - i > 1, startCorner = i > 0 || lines[li].closed, endCorner = j < segs || lines[li].closed;
            const bool startFree = !startCorner && isFree(false), endFree = !endCorner && isFree(true);
            double len = 0;
            for (size_t k = i; k < j; ++k) len += std::hypot(p[k + 1].x - p[k].x, p[k + 1].y - p[k].y);
            Pen n = most;
            const bool slant = !curve && std::abs(first.x) > 0.12 && std::abs(first.y) > 0.12;
            if (g_code && slant) {   // Latin: a slant is thick going down to the right, thin the other way
                const bool falls = first.x * first.y < 0;
                const bool thick = among("Zz7") ? !falls : falls;
                n = {thick ? n.x * 1.12 : n.y * 1.35, n.y};
            }
            if (g_code == 'N' && !slant) n.x = n.y * 1.35;
            // Hangul's slanting lines and long curves: thinner towards a free foot on the left, from
            // a thin start to a full foot on the right.
            double from = 1, to = 1;
            if (!g_code && (slant || curve) && endFree && last.y < -0.2) { if (last.x < 0) { from = 1.05; to = 0.4; } else { from = 0.6; to = 1.15; } }
            if (!g_code && !slant && !curve && std::abs(first.x) < 0.12 && endFree && first.y < 0) to = 0.88;
            // Flat ends, out past the last point as far as the pen reaches that way: right angles meet square.
            const auto past = [&](const Pt& w) { return w.x == 0 && w.y == 0 ? 0 : 1 / std::hypot(w.x / n.x, w.y / n.y); };
            // (A level line that ends on another stops inside it. A slant turning a corner has the
            // pen's own oval there: a flat end would stick out of the other line.)
            const auto reachPast = [&](const Pt& w, bool free, bool corner) {
                if (corner && slant) return 0.0;
                if (!free && !corner && std::abs(w.y) < 0.12) return n.y;
                return static_cast<double>(past(w));
            };
            std::vector<Pt> l, r;
            double gone = 0;
            for (size_t k = i; k <= j; ++k) {
                if (k > i) gone += std::hypot(p[k].x - p[k - 1].x, p[k].y - p[k - 1].y);
                const Pt a = way(k > i ? k - 1 : k), b = way(k < j ? k : k - 1);
                const double wl = std::hypot(a.x + b.x, a.y + b.y), tx = (a.x + b.x) / wl, ty = (a.y + b.y) / wl;
                const double by = from + (to - from) * gone / std::max(1e-9, len);
                const Pt o = side({n.x * by, n.y * std::max(by, 0.7)}, tx, ty);
                const double ext = k == i && !curve ? -reachPast(first, startFree, startCorner) : k == j && !curve ? reachPast(last, endFree, endCorner) : 0;
                l.push_back({p[k].x + ext * tx + o.x, p[k].y + ext * ty + o.y, true});
                r.push_back({p[k].x + ext * tx - o.x, p[k].y + ext * ty - o.y, true});
            }
            Contour c = l;
            c.insert(c.end(), r.rbegin(), r.rend());
            shape(std::move(c), out);
            const auto dot = [&](Pt e, double rx, double ry) { Contour d; arc(d, e.x, e.y, rx, ry, 0, 2 * std::numbers::pi); d.pop_back(); shape(std::move(d), out); };
            if (curve) {
                const bool ball = among("cfrj");
                if (!startCorner) { if (ball && startFree && first.y < 0.9 && p[i].y > 300) dot(p[i], n.x * 1.1, n.x * 1.1); else dot(p[i], n.x * from * 0.8, n.y * 0.9); }
                if (!endCorner) { if (ball && endFree && (g_code == 'j' || p[j].y > 300)) dot(p[j], n.x * 1.1, n.x * 1.1); else dot(p[j], n.x * to * 0.8, n.y * 0.9); }
            }
            if (endCorner && (slant || curve)) dot(p[j], n.x * 0.9, n.y);
            if (startCorner && slant) dot(p[i], n.x * 0.9, n.y);
            const bool straightStart = std::abs(way(i).x - 0) < 0.12 || std::abs(way(i).y) < 0.12 || slant, straightEnd = std::abs(last.x) < 0.12 || std::abs(last.y) < 0.12 || slant;
            const double l0 = std::hypot(p[i + 1].x - p[i].x, p[i + 1].y - p[i].y), l1 = std::hypot(p[j].x - p[j - 1].x, p[j].y - p[j - 1].y);
            if (straightStart && l0 > g_half * 1.5) finish(p[i], -first.x, -first.y, l0, n, startFree, false, left, out);
            // (Only a corner that turns down, ㄱ's, has the rise.)
            const bool down = j < segs && way(j).y < -0.7;
            if (straightEnd && l1 > g_half * 1.5) finish(p[j], last.x, last.y, l1, n, endFree, endCorner && down, left, out);
            i = j;
        }
    }
}

// A letter's steps, through `at` (the grid to the em) and the ovals' scales `sx`, `sy`.
template <class At>
void drawWith(const Letter& l, At at, double sx, double sy, std::vector<Contour>& out) {
    std::vector<Line> lines;   // (Serif: drawn together at the end, each knowing the others)
    for (const Step& s : l) {
        if (s.kind == 'o' && s.v.size() >= 4) {
            const Pt c = at(s.v[0], s.v[1]);
            const double rx = sx * s.v[2], ry = sy * s.v[3];
            g_length += std::numbers::pi * (3 * (rx + ry) - std::sqrt((3 * rx + ry) * (rx + 3 * ry)));   // (Ramanujan)
            Contour outer, inner;
            if (g_serif) {
                const Pen n = pen();
                g_length += std::numbers::pi * (3 * (rx + ry) - std::sqrt((3 * rx + ry) * (rx + 3 * ry))) * ((n.x + n.y) / (2 * g_half) - 1);
                arc(outer, c.x, c.y, rx + n.x, ry + n.y, 0, 2 * std::numbers::pi);
                outer.pop_back();
                shape(outer, out);
                if (rx > n.x && ry > n.y) {
                    arc(inner, c.x, c.y, rx - n.x, ry - n.y, 0, 2 * std::numbers::pi);
                    inner.pop_back();
                    orient(inner, true);
                    out.push_back(inner);
                }
                continue;
            }
            arc(outer, c.x, c.y, rx + g_half, ry + g_half, 0, 2 * std::numbers::pi);
            outer.pop_back();
            orient(outer, false);
            out.push_back(outer);
            if (rx > g_half && ry > g_half) {
                arc(inner, c.x, c.y, rx - g_half, ry - g_half, 0, 2 * std::numbers::pi);
                inner.pop_back();
                orient(inner, true);
                out.push_back(inner);
            }
            continue;
        }
        std::vector<Pt> pts;
        for (size_t i = 0; i + 1 < s.v.size(); i += 2) pts.push_back(at(s.v[i], s.v[i + 1]));
        const bool closed = s.kind == 'P' && pts.size() > 2;
        if (closed) pts.push_back(pts.front());
        // (A dot is a line of no length: it has no way to go, and is round in Serif too.)
        double longest = 0;
        for (const Pt& q : pts) longest = std::max(longest, std::hypot(q.x - pts[0].x, q.y - pts[0].y));
        if (g_serif && !pts.empty() && longest < 1e-6) {
            Contour d;
            arc(d, pts[0].x, pts[0].y, g_half * 1.25, g_half * 1.25, 0, 2 * std::numbers::pi);
            d.pop_back();
            shape(std::move(d), out);
            continue;
        }
        if (g_serif && pts.size() > 1) {
            // (Its length as a round pen's of the same ink: an upright counts for more than a level line.)
            const Pen n = penNow();
            for (size_t i = 0; i + 1 < pts.size(); ++i) g_length += std::hypot(n.x * (pts[i + 1].y - pts[i].y), n.y * (pts[i + 1].x - pts[i].x)) / g_half;
            lines.push_back({pts, closed});
            continue;
        }
        if (g_bend > 0 && pts.size() > 2) {
            bentLine(pts, closed, out);
            continue;
        }
        for (size_t i = 0; i + 1 < pts.size(); ++i) {
            out.push_back(stroke(pts[i], pts[i + 1]));
            g_length += std::hypot(pts[i + 1].x - pts[i].x, pts[i + 1].y - pts[i].y);
        }
        if (pts.size() == 1) out.push_back(stroke(pts[0], pts[0]));
    }
    if (!lines.empty()) serifLines(lines, out);
}

// A jamo's steps in its box (the box shrunk by half a line, so the lines stay in it).
void draw(const Letter& l, Box box, std::vector<Contour>& out) {
    const double w = (g_right - g_left) / 100, hgt = (kTop - kBottom) / 100;
    double ix = g_half, iy = g_half;
    struct Back { ~Back() { g_letterPen = {0, 0}; } } back;
    if (g_serif) {
        g_letterPen = letterPen(l, (box.x1 - box.x0) * w, (box.y1 - box.y0) * hgt);
        ix = g_letterPen.x, iy = g_letterPen.y;
    }
    const double x0 = g_left + box.x0 * w + ix, x1 = g_left + box.x1 * w - ix;
    const double y0 = kTop - box.y0 * hgt - iy, y1 = kTop - box.y1 * hgt + iy;
    const auto at = [&](double u, double v) { return Pt{x0 + (x1 - x0) * u / 100, y0 + (y1 - y0) * v / 100, true}; };
    drawWith(l, at, std::abs(x1 - x0) / 100, std::abs(y1 - y0) / 100, out);
}

// A Latin letter: its grid is 7 units of the em to one, the capitals 700 high on the baseline.
// Each side gets kSide more than latin.txt draws (its sides there are where the lines' middles
// may go; the round lines need more room than that).
constexpr double kLatin = 7, kSide = 5;
// (Serif: room for a foot too, and 24 units past it; a stem is 9 from its letter's side.)
double sideRoom() { return g_serif ? (pen().x + std::min(pen().x * 1.25, kFoot) + 24) / kLatin - 9 : kSide; }
// A sign of Korean text (latin.txt's section of them: ※ 「 」 、 。) is a syllable wide, whatever
// width it's drawn on. In Mono only those a terminal gives two cells (from U+2E80; ※ has one).
bool syllableWide(const Latin& l) { return g_mono ? l.code >= 0x2E80 : l.width >= 120; }
// Its advance: as wide as latin.txt draws it and its sides; a sign of Korean text a syllable's;
// in Mono every other one 500, one cell.
int latinAdvance(const Latin& l) {
    if (syllableWide(l)) return g_advance;
    return g_mono ? 500 : static_cast<int>(std::lround((l.width + 2 * sideRoom()) * kLatin));
}
// Drawn in its advance: what's wider than the room there narrowed (its points, not its lines:
// they keep their width), what's narrower in the middle.
// In Mono its lines are heavier by kMonoLatin: a terminal's text is read letter by letter, small,
// and at X Hangul's weight it came out lighter than the terminals' usual (70 units against
// DejaVu Sans Mono's 90). The Korean keeps its weight: a syllable has more lines.
constexpr double kMonoLatin = 1.15;
std::vector<Contour> latinGlyph(const Latin& l) {
    std::vector<Contour> out;
    const double keep = g_half;
    if (g_mono) g_half *= kMonoLatin;
    g_code = l.base ? l.base : l.code;
    struct Back { double& h; double v; ~Back() { h = v; g_code = 0; } } back{g_half, keep};
    const double room = latinAdvance(l) / kLatin - 2 * sideRoom();
    const double sx = l.width > room ? room / l.width : 1, dx = l.width < room ? (room - l.width) / 2 : 0;
    drawWith(l.how, [&](double u, double v) { return Pt{(u * sx + dx + sideRoom()) * kLatin, (100 - v) * kLatin, true}; }, kLatin * sx, kLatin, out);
    return out;
}

// ── Syllables ─────────────────────────────────────────────────────────────────

const char* const kInitial[19] = {"ㄱ", "ㄲ", "ㄴ", "ㄷ", "ㄸ", "ㄹ", "ㅁ", "ㅂ", "ㅃ", "ㅅ", "ㅆ", "ㅇ", "ㅈ", "ㅉ", "ㅊ", "ㅋ", "ㅌ", "ㅍ", "ㅎ"};
const char* const kVowel[21] = {"ㅏ", "ㅐ", "ㅑ", "ㅒ", "ㅓ", "ㅔ", "ㅕ", "ㅖ", "ㅗ", "ㅘ", "ㅙ", "ㅚ", "ㅛ", "ㅜ", "ㅝ", "ㅞ", "ㅟ", "ㅠ", "ㅡ", "ㅢ", "ㅣ"};
const char* const kFinal[28] = {"", "ㄱ", "ㄲ", "ㄳ", "ㄴ", "ㄵ", "ㄶ", "ㄷ", "ㄹ", "ㄺ", "ㄻ", "ㄼ", "ㄽ", "ㄾ", "ㄿ", "ㅀ", "ㅁ", "ㅂ", "ㅄ", "ㅅ", "ㅆ", "ㅇ", "ㅈ", "ㅊ", "ㅋ", "ㅌ", "ㅍ", "ㅎ"};

// Letters made of two: doubles and compound finals, side by side; mixed vowels, a
// horizontal one and a vertical one.
const std::map<std::string, std::pair<std::string, std::string>> kTwo = {
    {"ㄲ", {"ㄱ", "ㄱ"}}, {"ㄸ", {"ㄷ", "ㄷ"}}, {"ㅃ", {"ㅂ", "ㅂ"}}, {"ㅆ", {"ㅅ", "ㅅ"}}, {"ㅉ", {"ㅈ", "ㅈ"}},
    {"ㄳ", {"ㄱ", "ㅅ"}}, {"ㄵ", {"ㄴ", "ㅈ"}}, {"ㄶ", {"ㄴ", "ㅎ"}}, {"ㄺ", {"ㄹ", "ㄱ"}}, {"ㄻ", {"ㄹ", "ㅁ"}},
    {"ㄼ", {"ㄹ", "ㅂ"}}, {"ㄽ", {"ㄹ", "ㅅ"}}, {"ㄾ", {"ㄹ", "ㅌ"}}, {"ㄿ", {"ㄹ", "ㅍ"}}, {"ㅀ", {"ㄹ", "ㅎ"}}, {"ㅄ", {"ㅂ", "ㅅ"}},
    {"ㅘ", {"ㅗ", "ㅏ"}}, {"ㅙ", {"ㅗ", "ㅐ"}}, {"ㅚ", {"ㅗ", "ㅣ"}}, {"ㅝ", {"ㅜ", "ㅓ"}}, {"ㅞ", {"ㅜ", "ㅔ"}}, {"ㅟ", {"ㅜ", "ㅣ"}}, {"ㅢ", {"ㅡ", "ㅣ"}},
};

enum class Kind { Vertical, Horizontal, Mixed };
Kind kindOf(int v) {
    if (v == 8 || v == 12 || v == 13 || v == 17 || v == 18) return Kind::Horizontal;   // ㅗ ㅛ ㅜ ㅠ ㅡ
    if (v == 9 || v == 10 || v == 11 || v == 14 || v == 15 || v == 16 || v == 19) return Kind::Mixed;
    return Kind::Vertical;
}

// A consonant (or a double, two of it) in a box.
void consonant(const std::string& jamo, char where, Box b, std::vector<Contour>& out) {
    if (const auto two = kTwo.find(jamo); two != kTwo.end()) {
        // Mono's bold, read at a terminal's 13 px: a double's lines are thinner (half their
        // width 36 beside a vowel, 42 with more room), or its two letters' run together (ㅆ's
        // four legs were a blot).
        const double keep = g_half;
        struct Back { double v; ~Back() { g_half = v; } } back{keep};
        if (g_thin_doubles) g_half = std::min(g_half, b.x1 - b.x0 < 62 ? 36.0 : 42.0);
        const double mid = (b.x0 + b.x1) / 2, gap = (b.x1 - b.x0) * (g_serif ? 0.07 : 0.04);
        consonant(two->second.first, where, {b.x0, b.y0, mid - gap, b.y1}, out);
        consonant(two->second.second, where, {mid + gap, b.y0, b.x1, b.y1}, out);
        return;
    }
    if (const Letter* l = letter(jamo, where)) draw(*l, b, out);
}

void vowel(const std::string& jamo, Box b, std::vector<Contour>& out) {
    if (const Letter* l = letter(jamo, '*')) draw(*l, b, out);
}

// The boxes, by the vowel's kind and whether there's a final (in the 100 x 100, y down).
std::vector<Contour> syllable(int l, int v, int t) {
    std::vector<Contour> out;
    const Kind k = kindOf(v);
    const bool fin = t != 0;
    const std::string vw = kVowel[v];
    // Two-stemmed vowels (ㅐ ㅒ ㅔ ㅖ, and ㅙ ㅞ) get a wider column, the initial less: in the
    // narrow one their stems crowded and the syllable leaned right (hangul_check).
    const bool wide = v == 1 || v == 3 || v == 5 || v == 7 || v == 10 || v == 15;
    // A heavy final (ㄹ ㅌ, and the compounds of ㄹ) a little shorter at the bottom, its weight higher:
    // over one, ㄴ and ㅅ sat low (늘 닡; hangul_check).
    const std::string ft = kFinal[t];
    const double heavy = ft == "ㄹ" || ft == "ㅌ" || (kTwo.count(ft) && kTwo.at(ft).first == "ㄹ") ? 3 : 0;
    // A final ㅌ starts higher, the rest above it shorter by as much: its three bars are whole on
    // the left, and in a final's usual height their gaps came to under half a pixel at 13 px
    // and filled in (small text). ㄹ and ㅂ have short forms instead (hangul.txt): the finals'
    // proportions are kept.
    const double tall = ft == "ㅌ" ? 10 : 0;
    const double split = wide ? 47 : 58, edge = wide ? 88 : 94;
    if (k == Kind::Vertical) {
        consonant(kInitial[l], 'v', fin ? Box{6, 6, split - 2, 50 - tall} : Box{6, 12, split - 2, 88}, out);
        vowel(vw, fin ? Box{split + 2, 2, edge, 60 - tall} : Box{split + 2, 2, edge, 98}, out);
        if (fin) consonant(kFinal[t], 't', {14, 64 - tall, 84, 96 - heavy}, out);
    } else if (k == Kind::Horizontal) {
        // Without a final the initial takes more of the square and the vowel sits lower: they
        // came out a fifth shorter than the rest (그 브 프; hangul_check).
        // (Over a tall final the vowel's band moves up nearly whole: shrunk from below, ㅡ sat on
        // the final, 끝.)
        consonant(kInitial[l], 'h', fin ? Box{18, 2, 82, 34 - tall * 0.7} : Box{12, 2, 88, 56}, out);
        vowel(vw, fin ? Box{4, 34 - tall * 0.7, 96, 62 - tall} : Box{4, 54, 96, 98}, out);
        if (fin) consonant(kFinal[t], 't', {16, 66 - tall, 84, 96 - heavy}, out);
    } else {
        const auto& parts = kTwo.at(vw);
        const double stem = wide ? 62 : 68;
        consonant(kInitial[l], 'm', fin ? Box{8, 4, stem - 12, 32 - tall / 2} : Box{8, 6, stem - 10, 44}, out);
        vowel(parts.first, fin ? Box{4, 32 - tall / 2, stem - 2, 62 - tall} : Box{4, 44, stem, 90}, out);
        vowel(parts.second, fin ? Box{stem, 2, edge + 2, 64 - tall} : Box{stem + 2, 2, edge + 2, 98}, out);
        if (fin) consonant(kFinal[t], 't', {14, 68 - tall, 84, 96 - heavy}, out);
    }
    return out;
}

// The 51 compatibility jamo (U+3131–3163), alone.
std::vector<Contour> alone(uint32_t c) {
    static const char* const kAll[51] = {"ㄱ", "ㄲ", "ㄳ", "ㄴ", "ㄵ", "ㄶ", "ㄷ", "ㄸ", "ㄹ", "ㄺ", "ㄻ", "ㄼ", "ㄽ", "ㄾ", "ㄿ", "ㅀ", "ㅁ",
                                         "ㅂ", "ㅃ", "ㅄ", "ㅅ", "ㅆ", "ㅇ", "ㅈ", "ㅉ", "ㅊ", "ㅋ", "ㅌ", "ㅍ", "ㅎ", "ㅏ", "ㅐ", "ㅑ", "ㅒ",
                                         "ㅓ", "ㅔ", "ㅕ", "ㅖ", "ㅗ", "ㅘ", "ㅙ", "ㅚ", "ㅛ", "ㅜ", "ㅝ", "ㅞ", "ㅟ", "ㅠ", "ㅡ", "ㅢ", "ㅣ"};
    std::vector<Contour> out;
    const std::string j = kAll[c - 0x3131];
    if (c < 0x314F) {
        consonant(j, 'a', {20, 16, 80, 84}, out);
    } else if (const auto two = kTwo.find(j); two != kTwo.end()) {
        vowel(two->second.first, {10, 40, 70, 84}, out);
        vowel(two->second.second, {64, 8, 92, 92}, out);
    } else {
        const bool flat = j == "ㅗ" || j == "ㅛ" || j == "ㅜ" || j == "ㅠ" || j == "ㅡ";
        vowel(j, flat ? Box{12, 28, 88, 80} : Box{30, 8, 74, 92}, out);
    }
    return out;
}

// ── The font file ─────────────────────────────────────────────────────────────

struct Bytes {
    std::string s;
    void u8(int v) { s += static_cast<char>(v & 0xFF); }
    void u16(int v) { u8(v >> 8); u8(v); }
    void u32(uint32_t v) { u16(static_cast<int>(v >> 16)); u16(static_cast<int>(v & 0xFFFF)); }
    void pad() { while (s.size() % 4) s += '\0'; }
};

uint32_t checksum(const std::string& s) {
    uint32_t sum = 0;
    for (size_t i = 0; i < s.size(); i += 4) {
        uint32_t w = 0;
        for (size_t k = 0; k < 4; ++k) w = w << 8 | (i + k < s.size() ? static_cast<uint8_t>(s[i + k]) : 0);
        sum += w;
    }
    return sum;
}

struct Glyph { std::vector<Contour> contours; int advance = g_advance; };

std::string utf16be(const std::string& ascii) {
    std::string o;
    for (const char c : ascii) { o += '\0'; o += c; }
    return o;
}

bool write(const char* path, const std::vector<Glyph>& glyphs, const std::vector<std::pair<uint32_t, int>>& codes,
           int weight, const std::string& family, const std::string& style) {
    Bytes glyf, loca, hmtx;
    int xmin_all = 32767, ymin_all = 32767, xmax_all = -32768, ymax_all = -32768, max_pts = 0, max_cont = 0;
    for (const Glyph& g : glyphs) {
        loca.u32(static_cast<uint32_t>(glyf.s.size()));
        if (g.contours.empty()) { hmtx.u16(g.advance); hmtx.u16(0); continue; }
        int x0 = 32767, y0 = 32767, x1 = -32768, y1 = -32768, pts = 0;
        std::vector<int> ends;
        // The points as the file keeps them: rounded, and without an on-curve point midway
        // between two off-curve ones (TrueType puts it back), then each a step from the last,
        // a byte where it fits, with flags repeated (about a quarter of the size in all).
        struct P { int x, y; bool on; };
        std::vector<P> kept;
        for (const Contour& c : g.contours) {
            std::vector<P> r;
            for (const Pt& p : c) r.push_back({static_cast<int>(std::lround(p.x)), static_cast<int>(std::lround(p.y)), p.on});
            const size_t n = r.size();
            for (size_t i = 0; i < n; ++i) {
                const P& q = r[i];
                x0 = std::min(x0, q.x); x1 = std::max(x1, q.x); y0 = std::min(y0, q.y); y1 = std::max(y1, q.y);
                const P& a = r[(i + n - 1) % n];
                const P& b = r[(i + 1) % n];
                if (n > 3 && q.on && !a.on && !b.on && std::abs(2 * q.x - a.x - b.x) <= 1 && std::abs(2 * q.y - a.y - b.y) <= 1) continue;
                kept.push_back(q);
                ++pts;
            }
            ends.push_back(pts - 1);
        }
        Bytes flags, xs, ys;
        int px = 0, py = 0, last = -1, repeats = 0;
        const auto flush = [&] {
            if (last < 0) return;
            if (repeats == 0) flags.u8(last);
            else { flags.u8(last | 8); flags.u8(repeats); }
        };
        for (const P& q : kept) {
            const int dx = q.x - px, dy = q.y - py;
            int f = q.on ? 1 : 0;
            if (dx == 0) f |= 16;
            else if (std::abs(dx) < 256) { f |= 2 | (dx > 0 ? 16 : 0); xs.u8(std::abs(dx)); }
            else xs.u16(dx);
            if (dy == 0) f |= 32;
            else if (std::abs(dy) < 256) { f |= 4 | (dy > 0 ? 32 : 0); ys.u8(std::abs(dy)); }
            else ys.u16(dy);
            if (f == last && repeats < 255) ++repeats;
            else { flush(); last = f; repeats = 0; }
            px = q.x; py = q.y;
        }
        flush();
        glyf.u16(static_cast<int>(g.contours.size()));
        for (const int v : {x0, y0, x1, y1}) glyf.u16(v);
        for (const int e : ends) glyf.u16(e);
        glyf.u16(0);   // no instructions
        glyf.s += flags.s + xs.s + ys.s;
        glyf.pad();
        hmtx.u16(g.advance); hmtx.u16(x0);
        xmin_all = std::min(xmin_all, x0); ymin_all = std::min(ymin_all, y0);
        xmax_all = std::max(xmax_all, x1); ymax_all = std::max(ymax_all, y1);
        max_pts = std::max(max_pts, pts); max_cont = std::max(max_cont, static_cast<int>(g.contours.size()));
    }
    loca.u32(static_cast<uint32_t>(glyf.s.size()));
    const int n = static_cast<int>(glyphs.size());

    Bytes head;
    head.u32(0x00010000); head.u32(0x00010000); head.u32(0);   // version, revision, checkSumAdjustment (later)
    head.u32(0x5F0F3CF5); head.u16(0x000B); head.u16(kEm);
    for (int i = 0; i < 4; ++i) head.u32(0);                    // created, modified
    head.u16(xmin_all); head.u16(ymin_all); head.u16(xmax_all); head.u16(ymax_all);
    head.u16(weight >= 700 ? 1 : 0); head.u16(8); head.u16(2); head.u16(1); head.u16(0);   // macStyle, lowestRecPPEM, direction, long loca, glyf 0

    Bytes hhea;
    hhea.u32(0x00010000); hhea.u16(880); hhea.u16(-120); hhea.u16(90);
    hhea.u16(g_advance); hhea.u16(xmin_all); hhea.u16(g_advance - xmax_all); hhea.u16(xmax_all);
    hhea.u16(1); hhea.u16(0); hhea.u16(0);
    for (int i = 0; i < 4; ++i) hhea.u16(0);
    hhea.u16(0); hhea.u16(n);

    Bytes maxp;
    maxp.u32(0x00010000); maxp.u16(n); maxp.u16(max_pts); maxp.u16(max_cont);
    maxp.u16(0); maxp.u16(0); maxp.u16(2);
    for (int i = 0; i < 8; ++i) maxp.u16(0);

    Bytes os2;
    os2.u16(4); os2.u16(g_mono ? 500 : g_advance); os2.u16(weight); os2.u16(5); os2.u16(0);   // version, avg width, weight, width, fsType: installable
    for (const int v : {650, 600, 0, 75, 650, 600, 0, 350, 50, 300}) os2.u16(v);   // sub/superscript, strikeout
    os2.u16(0x0800);                                            // Korean, sans
    os2.u8(2); os2.u8(11); os2.u8(weight >= 700 ? 8 : weight >= 600 ? 7 : weight <= 300 ? 4 : 5);
    os2.u8(g_mono ? 9 : 0);                                   // panose: proportion (9, monospaced)
    for (int i = 0; i < 6; ++i) os2.u8(0);
    os2.u32(0); os2.u32(1u << (52 - 32) | 1u << (56 - 32)); os2.u32(0); os2.u32(0);   // compatibility jamo, syllables
    os2.s += "FBX ";
    os2.u16(weight >= 700 ? 0x20 : weight == 400 ? 0x40 : 0); os2.u16(0x0020); os2.u16(0xD7A3);
    os2.u16(880); os2.u16(-120); os2.u16(90); os2.u16(900); os2.u16(150);
    os2.u32(1u << 19); os2.u32(0);                              // Korean Wansung
    os2.u16(500); os2.u16(700); os2.u16(0); os2.u16(0x20); os2.u16(1);   // x-height, caps, default, break: a space

    // cmap: format 4, a segment for each run of codes whose glyphs follow each other.
    std::vector<std::pair<uint32_t, int>> map = codes;
    std::sort(map.begin(), map.end());
    std::vector<uint16_t> start, end;
    std::vector<int16_t> delta;
    for (size_t i = 0; i < map.size();) {
        size_t j = i;
        while (j + 1 < map.size() && map[j + 1].first == map[j].first + 1 && map[j + 1].second == map[j].second + 1) ++j;
        start.push_back(static_cast<uint16_t>(map[i].first));
        end.push_back(static_cast<uint16_t>(map[j].first));
        delta.push_back(static_cast<int16_t>(map[i].second - static_cast<int>(map[i].first)));
        i = j + 1;
    }
    start.push_back(0xFFFF); end.push_back(0xFFFF); delta.push_back(1);
    const int segs = static_cast<int>(start.size());
    int range = 1, sel = 0;
    while (range * 2 <= segs) { range *= 2; ++sel; }
    Bytes cmap, sub;
    sub.u16(4); sub.u16(16 + segs * 8); sub.u16(0);
    sub.u16(segs * 2); sub.u16(range * 2); sub.u16(sel); sub.u16(segs * 2 - range * 2);
    for (const auto e : end) sub.u16(e);
    sub.u16(0);
    for (const auto st : start) sub.u16(st);
    for (const auto d : delta) sub.u16(d);
    for (int i = 0; i < segs; ++i) sub.u16(0);
    cmap.u16(0); cmap.u16(1); cmap.u16(3); cmap.u16(1); cmap.u32(12);
    cmap.s += sub.s;

    // name: Windows English only; the PostScript name the family's without its spaces.
    std::string postscript;
    for (const char c : family) if (c != ' ') postscript += c;
    const std::vector<std::pair<int, std::string>> names = {
        {0, "Copyright 2026 the FreeBSD-X authors"}, {1, family}, {2, style}, {3, family + " " + style + " 0.7"},
        {4, family + " " + style}, {5, "Version 0.7"}, {6, postscript + "-" + style},
        {13, "This Font Software is licensed under the SIL Open Font License, Version 1.1."}, {14, "https://openfontlicense.org"}};
    Bytes name, strs;
    name.u16(0); name.u16(static_cast<int>(names.size())); name.u16(6 + 12 * static_cast<int>(names.size()));
    for (const auto& [id, text] : names) {
        const std::string u = utf16be(text);
        name.u16(3); name.u16(1); name.u16(0x0409); name.u16(id); name.u16(static_cast<int>(u.size())); name.u16(static_cast<int>(strs.s.size()));
        strs.s += u;
    }
    name.s += strs.s;

    Bytes post;
    post.u32(0x00030000); post.u32(0); post.u16(-100); post.u16(50);
    post.u32(g_mono ? 1 : 0);                                   // isFixedPitch
    for (int i = 0; i < 4; ++i) post.u32(0);

    // kern: the classic table, version 0, one horizontal subtable of pairs (HarfBuzz and
    // FreeType use it where there's no GPOS).
    std::map<uint32_t, int> glyph_of(codes.begin(), codes.end());
    std::map<std::pair<int, int>, int> pairs;
    for (const Kern& k : g_kerns) {
        const auto l = glyph_of.find(k.left), r = glyph_of.find(k.right);
        if (l != glyph_of.end() && r != glyph_of.end()) pairs[{l->second, r->second}] = static_cast<int>(std::lround(k.by * 7));
    }
    Bytes kern;
    const int np = static_cast<int>(pairs.size());
    int krange = 1, ksel = 0;
    while (krange * 2 <= np) { krange *= 2; ++ksel; }
    kern.u16(0); kern.u16(1);
    kern.u16(0); kern.u16(14 + 6 * np); kern.u16(0x0001);
    kern.u16(np); kern.u16(krange * 6); kern.u16(ksel); kern.u16((np - krange) * 6);
    for (const auto& [lr, by] : pairs) { kern.u16(lr.first); kern.u16(lr.second); kern.u16(by); }

    std::vector<std::pair<std::string, std::string>> tables = {
        {"OS/2", os2.s}, {"cmap", cmap.s}, {"glyf", glyf.s}, {"head", head.s}, {"hhea", hhea.s},
        {"hmtx", hmtx.s}, {"kern", kern.s}, {"loca", loca.s}, {"maxp", maxp.s}, {"name", name.s}, {"post", post.s}};
    Bytes font;
    const int nt = static_cast<int>(tables.size());
    int pow2 = 1, log2 = 0;
    while (pow2 * 2 <= nt) { pow2 *= 2; ++log2; }
    font.u32(0x00010000); font.u16(nt); font.u16(pow2 * 16); font.u16(log2); font.u16(nt * 16 - pow2 * 16);
    uint32_t offset = 12 + 16 * static_cast<uint32_t>(nt);
    size_t head_at = 0;
    for (auto& [tag, data] : tables) {
        font.s += tag;
        font.u32(checksum(data)); font.u32(offset); font.u32(static_cast<uint32_t>(data.size()));
        if (tag == "head") head_at = offset;
        offset += static_cast<uint32_t>((data.size() + 3) / 4 * 4);
    }
    for (auto& [tag, data] : tables) { font.s += data; font.pad(); }
    const uint32_t adjust = 0xB1B0AFBAu - checksum(font.s);
    for (int i = 0; i < 4; ++i) font.s[head_at + 8 + i] = static_cast<char>(adjust >> (24 - 8 * i));
    std::ofstream out(path, std::ios::binary);
    out << font.s;
    return static_cast<bool>(out);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: hangul_font hangul.txt out.ttf [--weight=400] [--name=\"X Hangul\"] [--mono] [--round] [--serif]\n");
        return 2;
    }
    int weight = 400;
    std::string family = "X Hangul";
    std::string latin = std::string(argv[1]).substr(0, std::string(argv[1]).rfind('/') + 1) + "latin.txt";   // (beside hangul.txt)
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if (a.rfind("--weight=", 0) == 0) weight = std::stoi(a.substr(9));
        else if (a.rfind("--name=", 0) == 0) family = a.substr(7);
        else if (a.rfind("--latin=", 0) == 0) latin = a.substr(8);
        else if (a == "--mono") g_mono = true;
        else if (a == "--round") g_bend = 150;
        else if (a == "--serif") g_serif = true;
    }
    // X Hangul Mono: a syllable two cells of 500, its square as wide as X Hangul's, in the middle;
    // the Latin letters one cell each, the narrow ones in their own forms (latin-mono.txt, beside
    // latin.txt, in place of theirs); no kerning (a cell is a cell).
    if (g_mono) {
        g_advance = 1000;
        g_left = 50; g_right = 950;
        if (family == "X Hangul") family = "X Hangul Mono";
    }
    // X Hangul Round: its corners bent (bentLine), its lines a little heavier.
    if (g_bend > 0 && family == "X Hangul") family = "X Hangul Round";
    if (g_serif && family == "X Hangul") family = "X Hangul Serif";
    // A line's width by the weight: 300 light, 400 regular, 600 semibold, 700 bold.
    g_half = weight <= 300 ? 23 : weight <= 400 ? 34 : weight <= 600 ? 45 : 53;
    g_thin_doubles = g_mono && weight >= 600;
    if (g_bend > 0) g_half *= 1.12;
    const std::string style = weight <= 300 ? "Light" : weight <= 400 ? "Regular" : weight <= 600 ? "SemiBold" : "Bold";
    if (!load(argv[1])) { std::fprintf(stderr, "hangul_font: can't read %s\n", argv[1]); return 1; }
    std::vector<Glyph> glyphs;
    if (g_mono) {
        const std::string mono = latin.substr(0, latin.rfind('/') + 1) + "latin-mono.txt";
        if (!loadLatin(mono)) { std::fprintf(stderr, "hangul_font: can't read %s\n", mono.c_str()); return 1; }
    }
    if (!loadLatin(latin)) { std::fprintf(stderr, "hangul_font: can't read %s\n", latin.c_str()); return 1; }
    if (g_mono) g_kerns.clear();
    std::vector<std::pair<uint32_t, int>> codes;   // code point, glyph
    const auto add = [&](uint32_t code, Glyph g) { codes.push_back({code, static_cast<int>(glyphs.size())}); glyphs.push_back(std::move(g)); };
    glyphs.push_back({});                                               // .notdef
    add(0x20, {{}, g_mono ? 500 : 300});                                // a space: as wide as Korean text's (Mono: a cell)
    for (const Latin& l : g_latin) add(l.code, {latinGlyph(l), latinAdvance(l)});
    add(0x3000, {{}, g_advance});                                        // the ideographic space, a syllable's
    for (uint32_t c = 0x3131; c <= 0x3163; ++c) add(c, {alone(c)});
    // A syllable's lines thinner the more of them there are, thicker the fewer, so that each
    // is about as dark as the rest (뼬 was dark, 그 light; hangul_check): their length against
    // the median, partly (the square root), 12% thinner at most, 16% thicker.
    const double half = g_half;
    std::vector<double> lengths(11172);
    for (int s = 0; s < 11172; ++s) {
        g_length = 0;
        (void)syllable(s / 588, s % 588 / 28, s % 28);
        lengths[static_cast<size_t>(s)] = g_length;
    }
    std::vector<double> sorted = lengths;
    std::nth_element(sorted.begin(), sorted.begin() + 5586, sorted.end());
    const double typical = sorted[5586];
    for (int s = 0; s < 11172; ++s) {
        g_half = half * std::clamp(std::sqrt(typical / lengths[static_cast<size_t>(s)]), g_serif ? 0.8 : 0.88, g_serif ? 1.32 : 1.16);
        add(0xAC00 + static_cast<uint32_t>(s), {syllable(s / 588, s % 588 / 28, s % 28)});
    }
    g_half = half;
    if (!write(argv[2], glyphs, codes, weight, family, style)) { std::fprintf(stderr, "hangul_font: can't write %s\n", argv[2]); return 1; }
    std::printf("hangul_font: %s, %s %d, %zu glyphs\n", argv[2], style.c_str(), weight, glyphs.size());
    return 0;
}
