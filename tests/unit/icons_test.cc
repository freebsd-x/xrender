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
