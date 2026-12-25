// The desktop's font, as chosen in Settings > Appearance (shared/desktop_font.h): X Hangul
// for Korean text when chosen and its files are found; the standard (here the desktop's own
// NanumGothic: fontconfig is given no fonts, as in bundled_font_test) when it isn't chosen,
// and when it's chosen but the files aren't there. Run three times, $FBX_TEST_CHOICE saying
// which: "found", "missing", "none" (each its own process: the choice is read once).
#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include <unistd.h>

#include "xrender/font_manager.h"

#include <ft2build.h>
#include FT_FREETYPE_H

using fbx::xrender::FontFace;
using fbx::xrender::FontManager;

namespace {
std::string g_dir;

std::string choice() {
    const char* c = std::getenv("FBX_TEST_CHOICE");
    return c ? c : "none";
}

class Chosen : public ::testing::Environment {
public:
    void SetUp() override {
        char tmpl[] = "/tmp/fbx-x-hangul-choice-XXXXXX";
        ASSERT_NE(::mkdtemp(tmpl), nullptr);
        g_dir = tmpl;
        std::ofstream(g_dir + "/fonts.conf")
            << "<?xml version=\"1.0\"?>\n<!DOCTYPE fontconfig SYSTEM \"fonts.dtd\">\n"
               "<fontconfig><cachedir>" << g_dir << "/cache</cachedir></fontconfig>\n";
        ::setenv("FONTCONFIG_FILE", (g_dir + "/fonts.conf").c_str(), 1);
        ::setenv("XDG_DATA_HOME", (g_dir + "/data").c_str(), 1);
        if (choice() != "none") {
            std::filesystem::create_directories(g_dir + "/data/freebsdx/desktop");
            std::ofstream(g_dir + "/data/freebsdx/desktop/desktop-font") << "x-hangul\n";
        }
        if (choice() == "missing") ::setenv("FBX_XHANGUL_DIR", (g_dir + "/nowhere").c_str(), 1);
        FontManager::init();
    }
    void TearDown() override {
        if (!g_dir.empty()) (void)std::system(("rm -rf '" + g_dir + "'").c_str());
    }
};
const auto* const kEnv = ::testing::AddGlobalTestEnvironment(new Chosen);

std::string familyOf(const FontFace* f) {
    return f && f->ft_face_ && f->ft_face_->family_name ? f->ft_face_->family_name : "";
}
std::string styleOf(const FontFace* f) {
    return f && f->ft_face_ && f->ft_face_->style_name ? f->ft_face_->style_name : "";
}
}  // namespace

TEST(XHangulChoice, KoreanTextGetsTheChosenFont) {
    FontFace* k = FontManager::getHangulFace();
    ASSERT_NE(k, nullptr) << "Korean text would draw as nothing";
    ASSERT_NE(FT_Get_Char_Index(k->ft_face_, 0xD7A3), 0u);   // 힣, the last syllable
    if (choice() == "found") EXPECT_EQ(familyOf(k), "X Hangul");
    else EXPECT_EQ(familyOf(k), "NanumGothic") << "not chosen, or not found: the standard";
}

TEST(XHangulChoice, BoldKoreanTextGetsItsBold) {
    FontFace* b = FontManager::getHangulFace(true);
    ASSERT_NE(b, nullptr);
    if (choice() == "found") {
        EXPECT_EQ(familyOf(b), "X Hangul");
        EXPECT_EQ(styleOf(b), "Bold");
    } else {
        EXPECT_EQ(familyOf(b), "NanumGothic");
    }
    EXPECT_NE(b, FontManager::getHangulFace()) << "bold text in the regular";
}

TEST(XHangulChoice, ItalicKoreanTextStillDraws) {
    FontFace* i = FontManager::getHangulFace(false, true);
    ASSERT_NE(i, nullptr);
    EXPECT_NE(FT_Get_Char_Index(i->ft_face_, 0xAC00), 0u);
}

// What X Hangul hasn't (Hanja) comes from the rest of the chain: the pan-CJK face is never it.
TEST(XHangulChoice, HanjaStillFromTheOtherFont) {
    FontFace* c = FontManager::getCjkFace();
    if (!c) GTEST_SKIP() << "no font with ideographs here";
    EXPECT_NE(familyOf(c), "X Hangul");
}
