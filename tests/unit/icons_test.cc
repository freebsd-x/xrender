// The built-in icons, emoji kept whole, and that no text of the desktop or the apps has a
// sign in it that only some fonts can draw.
#include "shared/icons.h"
#include "xrender/font_atlas.h"
#include "xrender/font_manager.h"
#include "xrender/text_shaper.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>

using namespace fbx::xrender;
namespace fs = std::filesystem;

namespace {
std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}
uint32_t decode(std::string_view s, size_t& i) {
    const auto b = static_cast<unsigned char>(s[i]);
    const int n = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
    uint32_t c = n == 1 ? b : b & (0xFFu >> (n + 1));
    for (int k = 1; k < n && i + k < s.size(); ++k) c = c << 6 | (static_cast<unsigned char>(s[i + static_cast<size_t>(k)]) & 0x3Fu);
    i += static_cast<size_t>(n);
    return c;
}
}  // namespace

TEST(Icons, EachDrawsSomething) {
    FontFace* face = FontManager::getIconFace();
    ASSERT_NE(face, nullptr);
    std::set<std::string> names;
    for (const auto& icon : fbx::shared::kIcons) {
        size_t i = 0;
        const FT_UInt glyph = FT_Get_Char_Index(face->ft_face_, decode(icon.icon, i));
        ASSERT_NE(glyph, 0u) << icon.name;
        ASSERT_EQ(FT_Load_Glyph(face->ft_face_, glyph, FT_LOAD_NO_BITMAP), 0) << icon.name;
        FT_BBox box;
        FT_Outline_Get_CBox(&face->ft_face_->glyph->outline, &box);
        // Something, and all of it within its own width.
        EXPECT_GT(box.xMax - box.xMin, 64) << icon.name;
        EXPECT_GT(box.yMax - box.yMin, 64) << icon.name;
        EXPECT_GE(box.xMin, 0) << icon.name;
        EXPECT_LE(box.xMax, face->ft_face_->glyph->advance.x + 64) << icon.name;
        EXPECT_TRUE(names.insert(icon.name).second) << icon.name << " is there twice";
        EXPECT_EQ(fbx::shared::withSigns(std::string("a ") + icon.icon + " b"), std::string("a ") + icon.sign + " b");
    }
}

TEST(Icons, TextTakesThemFromThere) {
    FontFace* text = FontManager::getFace();
    if (!text) GTEST_SKIP() << "no font here";
    const auto glyphs = TextShaper::getInstance().shapeText(ICON_BELL " Alerts", text->hb_font_, text->face_id_);
    ASSERT_EQ(glyphs.size(), 8u);
    EXPECT_EQ(glyphs[0].face_id_, FontManager::getIconFace()->face_id_);
    EXPECT_GT(glyphs[0].x_advance_, 0);
    EXPECT_EQ(glyphs[2].face_id_, text->face_id_);
}

// Four weights: each has every icon, its line as heavy as that text's strokes, and none
// has lost a hole the regular one has (the globe's panes, a ring's middle).
TEST(Icons, ComeInTheTextsWeight) {
    struct W { FontWeight text; FontFace* face; };
    const W light{FontWeight::Light, FontManager::getIconFace(FontWeight::Light)}, regular{FontWeight::Regular, FontManager::getIconFace()},
        semi{FontWeight::SemiBold, FontManager::getIconFace(FontWeight::SemiBold)}, bold{FontWeight::Bold, FontManager::getIconFace(FontWeight::Bold)};
    for (const W& w : {light, regular, semi, bold}) ASSERT_NE(w.face, nullptr);
    EXPECT_NE(light.face, regular.face);
    EXPECT_NE(semi.face, bold.face);
    EXPECT_EQ(FontManager::getIconFace(FontWeight::Medium), regular.face);
    EXPECT_EQ(FontManager::getIconFace(FontWeight::Black), bold.face);
    EXPECT_EQ(FontManager::faceForId(bold.face->face_id_, nullptr), bold.face);
    EXPECT_EQ(FontManager::faceForId(light.face->face_id_, nullptr), light.face);

    // How much of its box an icon inks, and how many of its outlines are holes.
    const auto drawn = [](FontFace* f, std::string_view icon, double& ink, int& holes) {
        size_t i = 0;
        ASSERT_EQ(FT_Load_Glyph(f->ft_face_, FT_Get_Char_Index(f->ft_face_, decode(icon, i)), FT_LOAD_NO_BITMAP | FT_LOAD_NO_SCALE), 0);
        const FT_Outline& o = f->ft_face_->glyph->outline;
        ink = 0;
        holes = 0;
        int start = 0;
        for (int c = 0; c < o.n_contours; ++c) {
            double area = 0;
            for (int k = start, j = o.contours[c]; k <= o.contours[c]; j = k++)
                area += static_cast<double>(o.points[j].x - o.points[k].x) * static_cast<double>(o.points[j].y + o.points[k].y);
            start = o.contours[c] + 1;
            ink += area / 2;
            if (std::abs(area) / 2 < 0.6 * (1.2 * 1024 / 24) * (1.2 * 1024 / 24)) continue;   // (a sliver: icon_font.cc's shapeOf)
            if (area < 0) ++holes;
        }
        ink = std::abs(ink);
    };
    int heavier = 0;
    for (const auto& icon : fbx::shared::kIcons) {
        double l = 0, r = 0, s = 0, b = 0;
        int hl = 0, hr = 0, hs = 0, hb = 0;
        drawn(light.face, icon.icon, l, hl);
        drawn(regular.face, icon.icon, r, hr);
        drawn(semi.face, icon.icon, s, hs);
        drawn(bold.face, icon.icon, b, hb);
        EXPECT_GT(l, 0) << icon.name;
        EXPECT_LE(l, r * 1.001) << icon.name;
        EXPECT_LE(r, s * 1.001) << icon.name;
        EXPECT_LE(s, b * 1.001) << icon.name;
        EXPECT_GE(hs, hr) << icon.name << " lost a hole in semibold";
        EXPECT_GE(hb, hr) << icon.name << " lost a hole in bold";
        if (std::string_view(icon.name) == "ring") { EXPECT_EQ(hr, 1); EXPECT_EQ(hb, 1); }
        if (std::string_view(icon.name) == "globe") EXPECT_EQ(hb, 6);
        if (b > r * 1.15) ++heavier;
    }
    // (Some hold back to keep their holes; most are plainly heavier.)
    EXPECT_GT(heavier, static_cast<int>(std::size(fbx::shared::kIcons)) * 3 / 4);
}

// An icon in a line of text: of that text's weight, and its middle on the middle of the
// text's capitals, within a pixel at the sizes the desktop uses.
TEST(Icons, SitOnTheTextsCapitals) {
    FontFace* text = FontManager::getFace();
    FontFace* bold = FontManager::getFace("", FontWeight::Bold);
    if (!text || !bold) GTEST_SKIP() << "no font here";
    for (FontFace* f : {text, bold}) {
        const auto glyphs = TextShaper::getInstance().shapeText(ICON_RING " H", f->hb_font_, f->face_id_);
        ASSERT_EQ(glyphs.size(), 3u);
        FontFace* icons = FontManager::getIconFace(FontManager::weightOf(f->face_id_));
        EXPECT_EQ(glyphs[0].face_id_, icons->face_id_);
        // Both in font units of their own em, as parts of it.
        ASSERT_EQ(FT_Load_Glyph(icons->ft_face_, glyphs[0].glyph_index_, FT_LOAD_NO_BITMAP | FT_LOAD_NO_SCALE), 0);
        FT_BBox ring;
        FT_Outline_Get_CBox(&icons->ft_face_->glyph->outline, &ring);
        const double ring_mid = (ring.yMin + ring.yMax) / 2.0 / icons->ft_face_->units_per_EM + glyphs[0].y_offset_ / GlyphCache::kRefSize;
        ASSERT_EQ(FT_Load_Glyph(f->ft_face_, glyphs[2].glyph_index_, FT_LOAD_NO_BITMAP | FT_LOAD_NO_SCALE), 0);
        FT_BBox h;
        FT_Outline_Get_CBox(&f->ft_face_->glyph->outline, &h);
        const double cap_mid = h.yMax / 2.0 / f->ft_face_->units_per_EM;
        for (const double px : {13.0, 16.0, 22.0}) EXPECT_LT(std::abs(ring_mid - cap_mid) * px, 1.0) << px;
        EXPECT_LT(std::abs(ring_mid - cap_mid), 0.012);
    }
    EXPECT_NE(FontManager::getIconFace(FontManager::weightOf(bold->face_id_)), FontManager::getIconFace(FontManager::weightOf(text->face_id_)));
}

// A colour icon comes as its layers, in their colours of the theme, one over the other at
// the icon's place; an icon of one colour as one glyph, as before. In every weight.
TEST(Icons, InColourComeAsTheirLayers) {
    FontFace* text = FontManager::getFace();
    if (!text) GTEST_SKIP() << "no font here";
    for (const FontWeight w : {FontWeight::Light, FontWeight::Regular, FontWeight::SemiBold, FontWeight::Bold}) {
        FontFace* icons = FontManager::getIconFace(w);
        ASSERT_NE(icons, nullptr);
        // 4 is xkit's ThemeRole::Accent, 15 AccentText, 7 TextSecondary, 10 Success.
        const auto roles = [&](const char* icon) {
            size_t i = 0;
            std::vector<int> out;
            for (const auto& l : FontManager::iconLayers(icons, FT_Get_Char_Index(icons->ft_face_, decode(icon, i)))) out.push_back(l.role);
            return out;
        };
        EXPECT_EQ(roles(ICON_FOLDER_COLOR), (std::vector<int>{4, 15}));
        EXPECT_EQ(roles(ICON_DRIVE_COLOR), (std::vector<int>{7, 10}));
        EXPECT_EQ(roles(ICON_FOLDER), std::vector<int>{});
        EXPECT_EQ(roles(ICON_BELL), std::vector<int>{});

        FontFace* f = w == FontWeight::Regular ? text : FontManager::getFace("", w);
        if (!f || FontManager::getIconFace(FontManager::weightOf(f->face_id_)) != icons) continue;
        const auto g = TextShaper::getInstance().shapeText("a" ICON_FOLDER_COLOR "b", f->hb_font_, f->face_id_);
        ASSERT_EQ(g.size(), 4u);
        EXPECT_EQ(g[1].face_id_, icons->face_id_);
        EXPECT_EQ(g[2].face_id_, icons->face_id_);
        EXPECT_EQ(g[1].role_, 4);
        EXPECT_EQ(g[2].role_, 15);
        EXPECT_NE(g[1].glyph_index_, g[2].glyph_index_);
        EXPECT_EQ(g[1].x_advance_, 0.0f);                         // the second over the first
        EXPECT_GT(g[2].x_advance_, 0.0f);
        EXPECT_EQ(g[1].y_offset_, g[2].y_offset_);
        EXPECT_EQ(g[1].cluster_, g[2].cluster_);
        EXPECT_EQ(g[0].role_, 0);
        EXPECT_EQ(g[3].role_, 0);
        // Each layer has something in it, inside the icon's box; the plain glyph is all of them.
        for (const auto& l : FontManager::iconLayers(icons, FT_Get_Char_Index(icons->ft_face_, 0x10F800 + 168))) {
            ASSERT_EQ(FT_Load_Glyph(icons->ft_face_, l.glyph, FT_LOAD_NO_BITMAP | FT_LOAD_NO_SCALE), 0);
            EXPECT_GT(icons->ft_face_->glyph->outline.n_points, 3);
        }
    }
}

// An icon that shows a value: below its top level, a glyph of its own whose parts not yet
// reached are fainter (in the text's colour, faint: ShapedGlyph::kSoftRole); at the top,
// the icon itself, in one colour.
TEST(Icons, ShowAValue) {
    using fbx::shared::iconAt;
    EXPECT_EQ(iconAt(ICON_WIFI, 1.0), ICON_WIFI);
    EXPECT_EQ(iconAt(ICON_WIFI, 0.95), ICON_WIFI);
    EXPECT_NE(iconAt(ICON_WIFI, 0.7), ICON_WIFI);
    EXPECT_NE(iconAt(ICON_WIFI, 0.7), iconAt(ICON_WIFI, 0.4));
    EXPECT_NE(iconAt(ICON_WIFI, 0.4), iconAt(ICON_WIFI, 0.0));
    EXPECT_EQ(iconAt(ICON_WIFI, 0.4), iconAt(ICON_WIFI, 0.5));
    EXPECT_EQ(iconAt(ICON_BELL, 0.2), ICON_BELL);                       // shows no value
    EXPECT_EQ(fbx::shared::withSigns(iconAt(ICON_BATTERY, 0.3)), "🔋");
    EXPECT_EQ(fbx::shared::withSigns(iconAt(ICON_VOLUME, 0.0) + " x"), "🔊 x");

    FontFace* text = FontManager::getFace();
    if (!text) GTEST_SKIP() << "no font here";
    FontFace* icons = FontManager::getIconFace();
    const auto layers = [&](const std::string& s) {
        std::vector<int> roles;
        for (const auto& g : TextShaper::getInstance().shapeText(s, text->hb_font_, text->face_id_)) {
            EXPECT_EQ(g.face_id_, icons->face_id_);
            EXPECT_NE(g.glyph_index_, 0u);
            roles.push_back(g.role_);
        }
        return roles;
    };
    EXPECT_EQ(layers(ICON_WIFI), std::vector<int>{0});
    // The dot lit, the arcs faint; then an arc lit too: the same two layers.
    EXPECT_EQ(layers(iconAt(ICON_WIFI, 0.0)), (std::vector<int>{0, ShapedGlyph::kSoftRole}));
    EXPECT_EQ(layers(iconAt(ICON_WIFI, 0.7)), (std::vector<int>{0, ShapedGlyph::kSoftRole}));
    // A battery nearly empty: its outline lit, its three bars faint; in every weight.
    for (const FontWeight w : {FontWeight::Light, FontWeight::Regular, FontWeight::SemiBold, FontWeight::Bold}) {
        FontFace* f = FontManager::getIconFace(w);
        size_t i = 0;
        const std::string low = iconAt(ICON_BATTERY, 0.05);
        const auto& l = FontManager::iconLayers(f, FT_Get_Char_Index(f->ft_face_, decode(low, i)));
        ASSERT_EQ(l.size(), 2u);
        EXPECT_EQ(l[1].role, ShapedGlyph::kSoftRole);
    }
}

TEST(Icons, HeaderIsTheLists) {
    const char* root = std::getenv("FBX_SOURCE");
    if (!root) GTEST_SKIP();
    std::istringstream list(slurp(fs::path(root) / "sdk/xrender/icons/icons.txt"));
    std::vector<std::string> names;
    for (std::string l; std::getline(list, l);)
        if (!l.empty() && l[0] != '#') { l = l.substr(0, l.find(' ')); if (l.ends_with('*')) l.pop_back(); names.push_back(l); }
    ASSERT_EQ(names.size(), std::size(fbx::shared::kIcons)) << "icon_font --header icons.txt include/shared/icons.h";
    for (size_t i = 0; i < names.size(); ++i) EXPECT_EQ(names[i], fbx::shared::kIcons[i].name);
}

TEST(Emoji, AreWhole) {
    const auto one = [](std::string_view s) {
        std::string out;
        for (const auto& r : TextShaper::emojiIn(s)) out += std::string(s.substr(r.begin, r.end - r.begin)) + "|";
        return out;
    };
    EXPECT_EQ(one("plain, 한글, 1234 → ok"), "");
    EXPECT_EQ(one("a 👨‍👩‍👧 b 🇰🇷 c 👍🏽"), "👨‍👩‍👧|🇰🇷|👍🏽|");
    EXPECT_EQ(one("1️⃣ and ☀️ but 1 and ☀"), "1️⃣|☀️|");
    EXPECT_EQ(one("😀😀"), "😀😀|");
    EXPECT_EQ(one("\xF0\x9F"), "");                       // cut short
}

TEST(Emoji, InColour) {
    FontFace* emoji = FontManager::getEmojiFace();
    FontFace* text = FontManager::getFace();
    if (!text || !emoji || !FT_HAS_COLOR(emoji->ft_face_)) GTEST_SKIP() << "no colour emoji here";
    const std::string s = "x👨‍👩‍👧🇰🇷y";
    const auto g = TextShaper::getInstance().shapeText(s, text->hb_font_, text->face_id_, emoji->hb_font_, emoji->face_id_);
    ASSERT_EQ(g.size(), 4u);                              // one for the family, one for the flag
    EXPECT_EQ(g[1].face_id_, emoji->face_id_);
    EXPECT_GT(g[1].x_advance_, 40);
    EXPECT_LT(g[1].x_advance_, 90);                       // for text of 48, not the picture's 136
    for (const bool colour : {true, false}) {
        auto cache = GlyphCache::create(colour);
        FontManager::ensureGlyphs(s, text, *cache);
        const auto* m = cache->lookup(g[1].face_id_, g[1].glyph_index_);
        ASSERT_NE(m, nullptr);
        EXPECT_EQ(m->colour_, colour);
        EXPECT_GT(m->height_, 35);
        EXPECT_LT(m->height_, 80);
        EXPECT_EQ(cache->isColour(m->page_), colour);
    }
}

// Text with a sign in it must use the icons (shared/icons.h), which are there whatever
// fonts are. (The Terminal and the Browser aren't looked at: most of theirs is others'.)
TEST(Icons, NoBareSignsInTheInterface) {
    const char* root = std::getenv("FBX_SOURCE");
    if (!root) GTEST_SKIP();
    std::vector<fs::path> dirs{"core/xshell/src", "core/lockscreen/src", "sdk/xkit/src"};
    for (const auto& e : fs::directory_iterator(fs::path(root) / "apps"))
        if (const auto n = e.path().filename().string(); n != "Terminal.xapp" && n != "Browser.xapp") dirs.push_back(fs::path("apps") / n / "src");
    const auto sign = [](uint32_t c) {
        return (c >= 0x2190 && c <= 0x21FF) || (c >= 0x2300 && c <= 0x23FF) || (c >= 0x2580 && c <= 0x27BF) ||
               (c >= 0x2B00 && c <= 0x2BFF) || (c >= 0x1F000 && c <= 0x1FBFF);
    };
    size_t looked = 0;
    for (const auto& d : dirs) {
        if (!fs::exists(fs::path(root) / d)) continue;
        for (const auto& e : fs::recursive_directory_iterator(fs::path(root) / d)) {
            if (e.path().extension() != ".cc" && e.path().extension() != ".h") continue;
            ++looked;
            std::istringstream lines(slurp(e.path()));
            int n = 0;
            for (std::string l; std::getline(lines, l);) {
                ++n;
                if (l.find("<<") != l.npos || l.find("LOG_") != l.npos || l.find("printf") != l.npos) continue;   // for the log
                bool in = false;
                for (size_t i = 0; i < l.size();) {
                    if (!in && l.compare(i, 2, "//") == 0) break;
                    if (l[i] == '"' && (i == 0 || l[i - 1] != '\\') && !(i && l[i - 1] == '\'')) { in = !in; ++i; continue; }
                    uint32_t c = 0;
                    if (in && l.compare(i, 2, "\\x") == 0) {          // written as its bytes
                        std::string bytes;
                        while (i + 3 < l.size() && l.compare(i, 2, "\\x") == 0) { bytes += static_cast<char>(std::strtol(l.substr(i + 2, 2).c_str(), nullptr, 16)); i += 4; }
                        for (size_t k = 0; k < bytes.size();) if (const uint32_t x = decode(bytes, k); sign(x)) c = x;
                    } else {
                        c = decode(l, i);
                    }
                    EXPECT_FALSE(in && sign(c)) << e.path().string() << ":" << n << ": U+" << std::hex << c << " in " << l;
                }
            }
        }
    }
    EXPECT_GT(looked, 60u);
}

// A name cut to a size in bytes ends where its last whole letter does, with no sign for the rest.
TEST(Shaping, ALetterCutInTwoIsntDrawn) {
    const FontFace* f = FontManager::getFace();
    if (!f) GTEST_SKIP() << "no font";
    const auto shape = [&](const std::string& s) { return TextShaper::getInstance().shapeText(s, f->hb_font_, f->face_id_); };
    for (const std::string whole : {"회의록", "é", "a", "x👨"}) {
        const auto want = shape(whole);
        for (const std::string part : {"\xEA", "\xEA\xB0", "\xC3", "\xF0\x9F\x91"}) {
            const auto got = shape(whole + part);
            ASSERT_EQ(got.size(), want.size()) << whole;
            for (size_t i = 0; i < got.size(); ++i) EXPECT_EQ(got[i].glyph_index_, want[i].glyph_index_) << whole;
        }
    }
    EXPECT_TRUE(shape("\xEA\xB0").empty());
    EXPECT_FALSE(shape("a\xB0\xB0\xB0\xB0").empty());        // (no letters at all: as before)
}
