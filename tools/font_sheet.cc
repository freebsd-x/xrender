// A test sheet for a font, Korean and English (manifest OWN-FONTS.md, step 1): one PNG that
// shows text in the desktop's four weights at the sizes it uses, the 2,350 syllables of
// KS X 1001 in a grid, and how many of the 11,172 there are. A letter no font has is a red
// box. Every font is judged on the same sheet: the desktop's, another, or our own.
//
//   font_sheet out.png --desktop                    the fonts the desktop picks (fontconfig)
//   font_sheet out.png --name N --regular a.ttf[,b.ttf] [--light …] [--semibold …] [--bold …]
//   font_sheet out.png --name N --variable v.ttf [--also b.ttf]   one font, its wght axis
//
// Fonts given as a list are tried in turn for each letter, as the desktop does (English from
// one, Hangul from the next). A weight not given is drawn with the nearest one, and says so.
// Drawn by FreeType without hinting, shaped by HarfBuzz: as the desktop's text, not its
// distance fields.

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#include <fontconfig/fontconfig.h>
#include <hb-ft.h>
#include <hb.h>
#define LIBICONV_PLUG   // (FreeBSD: libc's iconv, not the libiconv package's names)
#include <iconv.h>
#include <png.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

namespace {

struct Rgb { uint8_t r, g, b; };
constexpr Rgb kInk{20, 22, 28}, kGrey{110, 116, 128}, kRule{220, 223, 230}, kMissing{214, 40, 40};

// ── The page ──────────────────────────────────────────────────────────────────

struct Page {
    int w, h, used = 0;
    std::vector<uint8_t> px;
    Page(int width, int height) : w(width), h(height), px(static_cast<size_t>(width) * height * 3, 255) {}
    void blend(int x, int y, Rgb c, int a) {
        if (x < 0 || y < 0 || x >= w || y >= h || a <= 0) return;
        uint8_t* p = &px[(static_cast<size_t>(y) * w + x) * 3];
        p[0] = static_cast<uint8_t>((p[0] * (255 - a) + c.r * a) / 255);
        p[1] = static_cast<uint8_t>((p[1] * (255 - a) + c.g * a) / 255);
        p[2] = static_cast<uint8_t>((p[2] * (255 - a) + c.b * a) / 255);
        used = std::max(used, y + 1);
    }
    void rect(int x, int y, int rw, int rh, Rgb c) {
        for (int j = y; j < y + rh; ++j)
            for (int i = x; i < x + rw; ++i) blend(i, j, c, 255);
    }
    void box(int x, int y, int bw, int bh, Rgb c) {
        rect(x, y, bw, 1, c); rect(x, y + bh - 1, bw, 1, c);
        rect(x, y, 1, bh, c); rect(x + bw - 1, y, 1, bh, c);
    }
    bool save(const char* path) const {
        FILE* f = std::fopen(path, "wb");
        if (!f) return false;
        png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
        png_infop info = png ? png_create_info_struct(png) : nullptr;
        if (!info || setjmp(png_jmpbuf(png))) { png_destroy_write_struct(&png, &info); std::fclose(f); return false; }
        png_init_io(png, f);
        const int rows = std::min(h, used + 40);
        png_set_IHDR(png, info, w, rows, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
        png_write_info(png, info);
        for (int y = 0; y < rows; ++y) png_write_row(png, &px[static_cast<size_t>(y) * w * 3]);
        png_write_end(png, nullptr);
        png_destroy_write_struct(&png, &info);
        return std::fclose(f) == 0;
    }
};

// ── Fonts ─────────────────────────────────────────────────────────────────────

FT_Library g_ft = nullptr;

struct Face {
    std::string path;
    FT_Face ft = nullptr;
    int wght = 0;                       // a variable font's weight; 0: as it is
};

// A weight: the fonts tried in turn for each letter, and what it was made of.
struct Weight {
    const char* name;
    int value;
    std::vector<Face> faces;
    std::string note;                    // "drawn with Regular" when it wasn't given
};

bool open(Face& f) {
    if (FT_New_Face(g_ft, f.path.c_str(), 0, &f.ft) != 0) {
        std::fprintf(stderr, "font_sheet: can't open %s\n", f.path.c_str());
        return false;
    }
    if (f.wght && (f.ft->face_flags & FT_FACE_FLAG_MULTIPLE_MASTERS)) {
        FT_MM_Var* mm = nullptr;
        if (FT_Get_MM_Var(f.ft, &mm) == 0) {
            std::vector<FT_Fixed> at(mm->num_axis);
            for (FT_UInt i = 0; i < mm->num_axis; ++i) {
                at[i] = mm->axis[i].def;
                if (mm->axis[i].tag == FT_MAKE_TAG('w', 'g', 'h', 't'))
                    at[i] = std::clamp<FT_Fixed>(static_cast<FT_Fixed>(f.wght) << 16, mm->axis[i].minimum, mm->axis[i].maximum);
            }
            FT_Set_Var_Design_Coordinates(f.ft, mm->num_axis, at.data());
            FT_Done_MM_Var(g_ft, mm);
        }
    }
    return true;
}

std::vector<std::string> split(const std::string& list) {
    std::vector<std::string> out;
    size_t at = 0;
    for (size_t comma; (comma = list.find(',', at)) != std::string::npos; at = comma + 1) out.push_back(list.substr(at, comma - at));
    out.push_back(list.substr(at));
    std::erase(out, std::string());
    return out;
}

// What fontconfig gives the desktop for sans-serif at a weight, for a language ("" any).
std::string desktopFont(int weight, const char* lang) {
    FcPattern* p = FcPatternCreate();
    FcPatternAddString(p, FC_FAMILY, reinterpret_cast<const FcChar8*>("sans-serif"));
    FcPatternAddInteger(p, FC_WEIGHT, FcWeightFromOpenType(weight));
    if (*lang) FcPatternAddString(p, FC_LANG, reinterpret_cast<const FcChar8*>(lang));
    FcConfigSubstitute(nullptr, p, FcMatchPattern);
    FcDefaultSubstitute(p);
    FcResult r;
    FcPattern* m = FcFontMatch(nullptr, p, &r);
    std::string path;
    FcChar8* file = nullptr;
    if (m && FcPatternGetString(m, FC_FILE, 0, &file) == FcResultMatch) path = reinterpret_cast<const char*>(file);
    if (m) FcPatternDestroy(m);
    FcPatternDestroy(p);
    return path;
}

std::string baseName(const std::string& path) {
    const size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// ── Text ──────────────────────────────────────────────────────────────────────

std::vector<uint32_t> codepoints(const std::string& s) {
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

// Which of the weight's fonts draws `c`: the first that has it; -1: none.
int faceFor(const Weight& w, uint32_t c) {
    for (size_t i = 0; i < w.faces.size(); ++i)
        if (FT_Get_Char_Index(w.faces[i].ft, c) != 0) return static_cast<int>(i);
    return -1;
}

// Draws `text` from x with its baseline at y, `px` pixels to the em; returns where it ends.
// A letter no font has is a red box.
int draw(Page& page, const Weight& w, const std::string& text, int x, int y, int px, Rgb ink = kInk) {
    const auto cps = codepoints(text);
    size_t at = 0;
    while (at < cps.size()) {
        const int f = cps[at] == ' ' ? std::max(0, faceFor(w, 'a')) : faceFor(w, cps[at]);
        size_t end = at + 1;
        while (end < cps.size() && (cps[end] == ' ' ? f : faceFor(w, cps[end])) == f) ++end;
        if (f < 0) {                                       // nothing has these
            for (size_t i = at; i < end; ++i) {
                page.box(x + 1, y - px * 3 / 4, px * 3 / 5, px * 3 / 4, kMissing);
                x += px * 3 / 5 + 3;
            }
            at = end;
            continue;
        }
        FT_Face ft = w.faces[static_cast<size_t>(f)].ft;
        FT_Set_Pixel_Sizes(ft, 0, static_cast<FT_UInt>(px));
        hb_font_t* font = hb_ft_font_create_referenced(ft);
        hb_ft_font_set_load_flags(font, FT_LOAD_NO_HINTING);
        hb_buffer_t* buf = hb_buffer_create();
        hb_buffer_add_codepoints(buf, cps.data(), static_cast<int>(cps.size()), static_cast<unsigned>(at), static_cast<int>(end - at));
        hb_buffer_guess_segment_properties(buf);
        hb_shape(font, buf, nullptr, 0);
        unsigned n = 0;
        const hb_glyph_info_t* gi = hb_buffer_get_glyph_infos(buf, &n);
        const hb_glyph_position_t* gp = hb_buffer_get_glyph_positions(buf, &n);
        double pen = x;
        for (unsigned i = 0; i < n; ++i) {
            if (FT_Load_Glyph(ft, gi[i].codepoint, FT_LOAD_RENDER | FT_LOAD_NO_HINTING) == 0) {
                const FT_Bitmap& bm = ft->glyph->bitmap;
                const int gx = static_cast<int>(std::lround(pen + gp[i].x_offset / 64.0)) + ft->glyph->bitmap_left;
                const int gy = y - static_cast<int>(std::lround(gp[i].y_offset / 64.0)) - ft->glyph->bitmap_top;
                for (unsigned r = 0; r < bm.rows; ++r)
                    for (unsigned c = 0; c < bm.width; ++c)
                        page.blend(gx + static_cast<int>(c), gy + static_cast<int>(r), ink, bm.buffer[r * static_cast<unsigned>(bm.pitch) + c]);
            }
            pen += gp[i].x_advance / 64.0;
        }
        hb_buffer_destroy(buf);
        hb_font_destroy(font);
        x = static_cast<int>(std::lround(pen));
        at = end;
    }
    return x;
}

// The 2,350 syllables of KS X 1001 (EUC-KR rows B0–C8), in their order.
std::vector<std::string> ksx1001() {
    std::vector<std::string> out;
    iconv_t cd = iconv_open("UTF-8", "EUC-KR");
    if (cd == reinterpret_cast<iconv_t>(-1)) return out;
    for (int hi = 0xB0; hi <= 0xC8; ++hi)
        for (int lo = 0xA1; lo <= 0xFE; ++lo) {
            char in[2] = {static_cast<char>(hi), static_cast<char>(lo)}, utf[8] = {};
            char* ip = in;
            char* op = utf;
            size_t il = 2, ol = sizeof(utf);
            if (iconv(cd, &ip, &il, &op, &ol) != static_cast<size_t>(-1)) out.emplace_back(utf, sizeof(utf) - ol);
        }
    iconv_close(cd);
    return out;
}

std::string utf8(uint32_t c) {
    std::string s;
    if (c < 0x80) s += static_cast<char>(c);
    else if (c < 0x800) { s += static_cast<char>(0xC0 | c >> 6); s += static_cast<char>(0x80 | (c & 0x3F)); }
    else if (c < 0x10000) { s += static_cast<char>(0xE0 | c >> 12); s += static_cast<char>(0x80 | (c >> 6 & 0x3F)); s += static_cast<char>(0x80 | (c & 0x3F)); }
    return s;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: font_sheet out.png --desktop | --name N --regular a.ttf[,b.ttf] [--light …] [--semibold …] [--bold …] | --variable v.ttf [--also b.ttf]\n");
        return 2;
    }
    if (FT_Init_FreeType(&g_ft) != 0 || !FcInit()) return 1;
    std::vector<Weight> weights = {{"Light", 300, {}, {}}, {"Regular", 400, {}, {}}, {"Semibold", 600, {}, {}}, {"Bold", 700, {}, {}}};
    std::string name = "fonts", variable, also;
    bool desktop = false;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        const auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--desktop") desktop = true;
        else if (a == "--name") name = next();
        else if (a == "--variable") variable = next();
        else if (a == "--also") also = next();
        else if (a == "--light" || a == "--regular" || a == "--semibold" || a == "--bold") {
            const std::string which = a.substr(2);
            for (Weight& w : weights)
                if (strcasecmp(w.name, which.c_str()) == 0)
                    for (const std::string& p : split(next())) w.faces.push_back({p});
        } else {
            std::fprintf(stderr, "font_sheet: what is %s?\n", a.c_str());
            return 2;
        }
    }
    if (desktop) {
        name = "fontconfig's sans-serif at each weight (the desktop draws Korean in Regular and Bold only)";
        for (Weight& w : weights) {
            const std::string latin = desktopFont(w.value, ""), korean = desktopFont(w.value, "ko");
            if (!latin.empty()) w.faces.push_back({latin});
            if (!korean.empty() && korean != latin) w.faces.push_back({korean});
        }
    }
    if (!variable.empty())
        for (Weight& w : weights) {
            w.faces.push_back({variable, nullptr, w.value});
            for (const std::string& p : split(also)) w.faces.push_back({p});
        }
    // A weight not given: the nearest one's fonts.
    for (Weight& w : weights) {
        if (!w.faces.empty()) continue;
        const Weight* near = nullptr;
        for (const Weight& o : weights)
            if (!o.faces.empty() && o.note.empty() && (!near || std::abs(o.value - w.value) < std::abs(near->value - w.value))) near = &o;
        if (!near) { std::fprintf(stderr, "font_sheet: no fonts given\n"); return 2; }
        for (const Face& f : near->faces) w.faces.push_back({f.path, nullptr, f.wght});
        w.note = std::string("drawn with ") + near->name;
    }
    for (Weight& w : weights)
        for (Face& f : w.faces)
            if (!open(f)) return 1;

    const auto syllables = ksx1001();
    constexpr int kCols = 50, kCell = 34, kMargin = 40;
    const int width = kMargin * 2 + kCols * kCell;
    Page page(width, 9000);
    const Weight& regular = weights[1];
    const Weight& bold = weights[3];
    int y = kMargin + 30;

    // The heading, and what each weight is drawn with.
    draw(page, bold, "Font sheet: " + name, kMargin, y, 30);
    char when[32];
    const std::time_t now = std::time(nullptr);
    std::strftime(when, sizeof(when), "%Y-%m-%d", std::localtime(&now));
    y += 30;
    draw(page, regular, std::string(when) + "   FreeBSD-X  sdk/xrender/tools/font_sheet", kMargin, y, 13, kGrey);
    y += 10;
    for (const Weight& w : weights) {
        y += 20;
        std::string files;
        for (const Face& f : w.faces) {
            if (!files.empty()) files += ", then ";
            files += baseName(f.path) + (f.wght ? " at wght " + std::to_string(f.wght) : "");
        }
        draw(page, regular, std::string(w.name) + " " + std::to_string(w.value) + ": " + files + (w.note.empty() ? "" : "  (" + w.note + ")"),
             kMargin, y, 13, w.note.empty() ? kGrey : kMissing);
    }
    y += 24;
    page.rect(kMargin, y, width - 2 * kMargin, 1, kRule);

    // Each weight, at the desktop's sizes.
    for (const Weight& w : weights) {
        y += 34;
        draw(page, regular, std::string(w.name) + " " + std::to_string(w.value), kMargin, y, 13, kGrey);
        y += 30;
        draw(page, w, "The quick brown fox jumps over the lazy dog. 0123456789", kMargin, y, 17);
        y += 28;
        draw(page, w, "다람쥐 헌 쳇바퀴에 타고파. 키스의 고유조건은 입술끼리 만나야 하고 특별한 기술은 필요치 않다.", kMargin, y, 17);
        y += 24;
        draw(page, w, "Settings   Wi-Fi: 연결됨 (5 GHz)   배터리 82%   오후 3:42   Files › 문서 › 보고서 2026.pdf   Ctrl+Shift+T", kMargin, y, 13);
        y += 40;
        draw(page, w, "Hamburgefonstiv  한글 글꼴 시험  Typography 타이포그래피", kMargin, y, 26);
    }
    y += 30;
    page.rect(kMargin, y, width - 2 * kMargin, 1, kRule);

    // Large, where shapes show.
    y += 90;
    int x = draw(page, regular, "Rag 가나다 Wy 뷁  ", kMargin, y, 64);
    draw(page, bold, "Rag 가나다 Wy 뷁", x, y, 64);

    // The text sizes (11 caption to 24 large title).
    y += 30;
    for (const int size : {11, 13, 15, 17, 20, 24, 32}) {
        y += size + 12;
        const int end = draw(page, regular, std::to_string(size) + " px", kMargin, y, 11, kGrey);
        (void)end;
        draw(page, regular, "The desktop 바탕 화면, Aa 가 Ag 각 0O 영", kMargin + 70, y, size);
    }

    // Figures and punctuation.
    y += 50;
    draw(page, regular, "0123456789  $ € £ ¥ ₩  % & @ #  ( ) [ ] { }  ? ! . , : ;  ' \" ‘ ’ “ ”  - – — …  ½ × ÷ ±  · • ※ 〈 〉 「 」", kMargin, y, 22);
    // Pairs a font kerns, and Western Europe's letters.
    y += 36;
    draw(page, regular, "AVATAR  WAVE  Tokyo  Type  LT  F.  P,  r.  \"A\"  'Yes'  Ta Te To Ty  VA  Wo", kMargin, y, 22);
    y += 34;
    draw(page, regular, "déjà vu, Ça va, naïve, façade, Øresund, Straße, Ñandú, Ærø, señor, Zürich, São Paulo", kMargin, y, 22);
    y += 30;
    page.rect(kMargin, y, width - 2 * kMargin, 1, kRule);

    // Coverage: the 11,172 modern syllables.
    size_t have = 0;
    std::vector<uint32_t> lacking;
    for (uint32_t c = 0xAC00; c <= 0xD7A3; ++c) {
        if (faceFor(regular, c) >= 0) ++have;
        else if (lacking.size() < 40) lacking.push_back(c);
    }
    y += 34;
    char said[160];
    std::snprintf(said, sizeof(said), "%zu of the 11,172 modern syllables are in the Regular fonts. Not in KS X 1001, but in names and words:", have);
    draw(page, regular, said, kMargin, y, 15);
    y += 34;
    draw(page, regular, "똠 햏 뷁 펲 쌰 쓩 꺅 뙇 쀍 갂", kMargin, y, 26);
    if (!lacking.empty()) {
        y += 34;
        std::string some;
        for (const uint32_t c : lacking) some += utf8(c);
        draw(page, regular, "Missing, the first of them: " + some, kMargin, y, 17, kMissing);
    }

    // The 2,350 of KS X 1001, in a grid: uneven ones stand out.
    y += 44;
    char head[120];
    std::snprintf(head, sizeof(head), "The %zu syllables of KS X 1001, Regular, 24 px", syllables.size());
    draw(page, regular, head, kMargin, y, 15);
    y += 16;
    for (size_t i = 0; i < syllables.size(); ++i) {
        const int col = static_cast<int>(i % kCols), row = static_cast<int>(i / kCols);
        const int cx = kMargin + col * kCell, top = y + row * kCell;
        if (col == 0 && row % 2 == 1) page.rect(kMargin, top, kCols * kCell, kCell, {247, 248, 250});
        draw(page, regular, syllables[i], cx + 5, top + 26, 24);
    }
    y += static_cast<int>((syllables.size() + kCols - 1) / kCols) * kCell + 20;
    page.used = std::max(page.used, y);

    if (!page.save(argv[1])) { std::fprintf(stderr, "font_sheet: can't write %s\n", argv[1]); return 1; }
    std::printf("font_sheet: %s (%d x %d), %zu of 11172 syllables\n", argv[1], width, std::min(page.h, page.used + 40), have);
    return 0;
}
