// How even X Hangul's syllables are (manifest OWN-FONTS.md, step 3): each of the 11,172 drawn
// at 64 pixels by FreeType, as the desktop draws them, and measured: its ink (how dark it
// looks), its box (how big), and its middle (where its weight sits). Each is compared with
// all the syllables' median, and the groups' (the vowel beside, below or both, with a final
// or without) are listed: a group that sits lower or looks smaller than the rest is the
// rules' to fix, a single syllable a form's.
//   hangul_check font.ttf [sheet.png] [--worst=40]
// The sheet: the worst of each kind, each beside a syllable of median measure.
#include <ft2build.h>
#include FT_FREETYPE_H
#include <png.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr int kPx = 64;

struct Measure {
    int s = 0;                // the syllable, 0 to 11171
    double ink = 0;           // coverage, in the em square's share
    double top = 0, bottom = 0, left = 0, right = 0;   // the box, in em fractions (y down from the ascent)
    double cx = 0, cy = 0;    // the ink's middle
    int group = 0;
};

// The vowel's kind and whether there's a final: 0–5.
int groupOf(int s) {
    const int v = s % 588 / 28, t = s % 28;
    const bool h = v == 8 || v == 12 || v == 13 || v == 17 || v == 18;
    const bool m = v == 9 || v == 10 || v == 11 || v == 14 || v == 15 || v == 16 || v == 19;
    return (h ? 2 : m ? 4 : 0) + (t ? 1 : 0);
}
const char* const kGroups[6] = {"vowel beside", "vowel beside, final", "vowel below", "vowel below, final", "vowel both", "vowel both, final"};

std::string utf8(uint32_t c) {
    std::string s;
    s += static_cast<char>(0xE0 | c >> 12);
    s += static_cast<char>(0x80 | (c >> 6 & 0x3F));
    s += static_cast<char>(0x80 | (c & 0x3F));
    return s;
}

double median(std::vector<double> v) {
    if (v.empty()) return 0;
    std::nth_element(v.begin(), v.begin() + static_cast<ptrdiff_t>(v.size() / 2), v.end());
    return v[v.size() / 2];
}

// ── The sheet ─────────────────────────────────────────────────────────────────

struct Page {
    int w, h;
    std::vector<uint8_t> px;
    Page(int width, int height) : w(width), h(height), px(static_cast<size_t>(width) * height, 255) {}
    void blend(int x, int y, int a) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        uint8_t& p = px[static_cast<size_t>(y) * w + x];
        p = static_cast<uint8_t>(p * (255 - a) / 255);
    }
    void glyph(FT_Face face, uint32_t c, int x, int y) {   // y: the baseline
        if (FT_Load_Char(face, c, FT_LOAD_RENDER | FT_LOAD_NO_HINTING) != 0) return;
        const FT_Bitmap& b = face->glyph->bitmap;
        for (unsigned r = 0; r < b.rows; ++r)
            for (unsigned k = 0; k < b.width; ++k)
                blend(x + face->glyph->bitmap_left + static_cast<int>(k), y - face->glyph->bitmap_top + static_cast<int>(r),
                      b.buffer[r * static_cast<unsigned>(b.pitch) + k]);
    }
    void line(int x0, int x1, int y, int grey) {
        for (int x = x0; x < x1; ++x) if (y >= 0 && y < h && x >= 0 && x < w) px[static_cast<size_t>(y) * w + x] = static_cast<uint8_t>(grey);
    }
    bool save(const char* path) const {
        FILE* f = std::fopen(path, "wb");
        if (!f) return false;
        png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
        png_infop info = png ? png_create_info_struct(png) : nullptr;
        if (!info || setjmp(png_jmpbuf(png))) { png_destroy_write_struct(&png, &info); std::fclose(f); return false; }
        png_init_io(png, f);
        png_set_IHDR(png, info, w, h, 8, PNG_COLOR_TYPE_GRAY, PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
        png_write_info(png, info);
        for (int y = 0; y < h; ++y) png_write_row(png, &px[static_cast<size_t>(y) * w]);
        png_write_end(png, nullptr);
        png_destroy_write_struct(&png, &info);
        return std::fclose(f) == 0;
    }
};

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: hangul_check font.ttf [sheet.png] [--worst=40]\n");
        return 2;
    }
    const char* sheet = nullptr;
    int worst = 40;
    for (int i = 2; i < argc; ++i) {
        if (std::strncmp(argv[i], "--worst=", 8) == 0) worst = std::atoi(argv[i] + 8);
        else sheet = argv[i];
    }
    FT_Library lib;
    FT_Face face;
    if (FT_Init_FreeType(&lib) || FT_New_Face(lib, argv[1], 0, &face)) { std::fprintf(stderr, "hangul_check: can't open %s\n", argv[1]); return 1; }
    FT_Set_Pixel_Sizes(face, 0, kPx);
    const double ascent = 880.0 * kPx / face->units_per_EM;   // (the em's top, as the font says: 880)

    std::vector<Measure> all;
    for (int s = 0; s < 11172; ++s) {
        if (FT_Load_Char(face, 0xAC00 + static_cast<FT_ULong>(s), FT_LOAD_RENDER | FT_LOAD_NO_HINTING) != 0) continue;
        const FT_Bitmap& b = face->glyph->bitmap;
        Measure m;
        m.s = s;
        m.group = groupOf(s);
        double sum = 0, sx = 0, sy = 0;
        int x0 = 1 << 20, x1 = -1, y0 = 1 << 20, y1 = -1;
        for (unsigned r = 0; r < b.rows; ++r)
            for (unsigned k = 0; k < b.width; ++k) {
                const int a = b.buffer[r * static_cast<unsigned>(b.pitch) + k];
                if (a == 0) continue;
                const double x = face->glyph->bitmap_left + static_cast<int>(k) + 0.5, y = ascent - face->glyph->bitmap_top + r + 0.5;
                sum += a; sx += a * x; sy += a * y;
                if (a > 64) { x0 = std::min(x0, static_cast<int>(x)); x1 = std::max(x1, static_cast<int>(x)); y0 = std::min(y0, static_cast<int>(y)); y1 = std::max(y1, static_cast<int>(y)); }
            }
        if (sum == 0) continue;
        m.ink = sum / 255.0 / (kPx * kPx);
        m.cx = sx / sum / kPx; m.cy = sy / sum / kPx;
        m.left = x0 / static_cast<double>(kPx); m.right = (x1 + 1) / static_cast<double>(kPx);
        m.top = y0 / static_cast<double>(kPx); m.bottom = (y1 + 1) / static_cast<double>(kPx);
        all.push_back(m);
    }
    if (all.empty()) { std::fprintf(stderr, "hangul_check: no syllables in %s\n", argv[1]); return 1; }

    const auto col = [&](auto f, int group = -1) {
        std::vector<double> v;
        for (const Measure& m : all) if (group < 0 || m.group == group) v.push_back(f(m));
        return v;
    };
    const auto inkOf = [](const Measure& m) { return m.ink; };
    const auto cyOf = [](const Measure& m) { return m.cy; };
    const auto cxOf = [](const Measure& m) { return m.cx; };
    const auto hOf = [](const Measure& m) { return m.bottom - m.top; };
    const auto wOf = [](const Measure& m) { return m.right - m.left; };
    const auto topOf = [](const Measure& m) { return m.top; };
    const auto botOf = [](const Measure& m) { return m.bottom; };

    const double ink = median(col(inkOf)), cy = median(col(cyOf)), cx = median(col(cxOf)), hh = median(col(hOf)), ww = median(col(wOf));
    std::printf("hangul_check: %s, %zu syllables at %d px (em fractions; y down from the top)\n", argv[1], all.size(), kPx);
    std::printf("  all: ink %.3f, middle %.3f,%.3f, height %.3f, width %.3f\n\n", ink, cx, cy, hh, ww);
    std::printf("  %-22s %7s %8s %8s %8s %8s %8s %8s\n", "group", "count", "ink", "middle y", "top", "bottom", "height", "width");
    for (int g = 0; g < 6; ++g)
        std::printf("  %-22s %7zu %+8.3f %+8.3f %8.3f %8.3f %+8.3f %+8.3f\n", kGroups[g], col(inkOf, g).size(), median(col(inkOf, g)) - ink,
                    median(col(cyOf, g)) - cy, median(col(topOf, g)), median(col(botOf, g)), median(col(hOf, g)) - hh, median(col(wOf, g)) - ww);
    std::printf("  (ink, middle, height and width: against all the syllables' median)\n");

    // The worst of each kind, by how far from the median, in the median's own spread.
    struct Kind { const char* name; double (*score)(const Measure&, double, double, double, double, double); };
    const Kind kinds[] = {
        {"darkest (crowded)", [](const Measure& m, double ink, double, double, double, double) { return m.ink - ink; }},
        {"lightest (hollow)", [](const Measure& m, double ink, double, double, double, double) { return ink - m.ink; }},
        {"sits lowest", [](const Measure& m, double, double cy, double, double, double) { return m.cy - cy; }},
        {"sits highest", [](const Measure& m, double, double cy, double, double, double) { return cy - m.cy; }},
        {"smallest", [](const Measure& m, double, double, double, double, double hh) { return hh - (m.bottom - m.top); }},
        {"leans furthest left or right", [](const Measure& m, double, double, double cx, double, double) { return std::abs(m.cx - cx); }},
    };
    std::vector<std::vector<Measure>> lists;
    for (const Kind& k : kinds) {
        std::vector<Measure> v = all;
        std::sort(v.begin(), v.end(), [&](const Measure& a, const Measure& b) { return k.score(a, ink, cy, cx, ww, hh) > k.score(b, ink, cy, cx, ww, hh); });
        v.resize(std::min<size_t>(v.size(), static_cast<size_t>(worst)));
        std::printf("\n  %s (worst %.3f, %dth %.3f):", k.name, k.score(v[0], ink, cy, cx, ww, hh),
                    static_cast<int>(v.size()), k.score(v.back(), ink, cy, cx, ww, hh));
        for (size_t i = 0; i < v.size() && i < 24; ++i) std::printf(" %s", utf8(0xAC00 + static_cast<uint32_t>(v[i].s)).c_str());
        lists.push_back(std::move(v));
    }
    std::printf("\n");

    if (sheet) {
        // One row a kind: the median syllable first (가's rival: the one nearest all medians), then the worst.
        const Measure* mid = &all[0];
        double best = 1e9;
        for (const Measure& m : all) {
            const double d = std::abs(m.ink - ink) / ink + std::abs(m.cy - cy) * 4 + std::abs((m.bottom - m.top) - hh) * 2;
            if (d < best) { best = d; mid = &m; }
        }
        const int cell = 40, per = std::min(worst, 30), pad = 20;
        Page page(pad * 2 + cell * (per + 1) + 8, pad * 2 + static_cast<int>(lists.size()) * (cell + 18));
        FT_Set_Pixel_Sizes(face, 0, 32);
        for (size_t k = 0; k < lists.size(); ++k) {
            const int base = pad + static_cast<int>(k) * (cell + 18) + 32;
            page.line(pad, page.w - pad, base - 30, 220);
            page.line(pad, page.w - pad, base + 2, 235);
            page.glyph(face, 0xAC00 + static_cast<uint32_t>(mid->s), pad, base);
            for (int i = 0; i < per && i < static_cast<int>(lists[k].size()); ++i)
                page.glyph(face, 0xAC00 + static_cast<uint32_t>(lists[k][static_cast<size_t>(i)].s), pad + cell * (i + 1) + 8, base);
        }
        if (!page.save(sheet)) { std::fprintf(stderr, "hangul_check: can't write %s\n", sheet); return 1; }
        std::printf("  sheet: %s (each row: a syllable of median measure, then the worst: %s)\n", sheet,
                    "darkest, lightest, lowest, highest, smallest, leaning");
    }
    FT_Done_Face(face);
    FT_Done_FreeType(lib);
    return 0;
}
