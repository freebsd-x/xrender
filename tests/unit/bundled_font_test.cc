// Korean text with no Korean font installed: the desktop's own NanumGothic draws it.
// Fontconfig is given a configuration with no font directories at all (as a system
// without ko-nanum-gothic, or any font, would be); FBX_FONT_DIR is the source tree's
// sdk/xrender/fonts. Its own process: the manager decides its Korean font once.
#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <string>
#include <string_view>

#include <unistd.h>

#include "xrender/font_manager.h"

#include <ft2build.h>
#include FT_FREETYPE_H

using fbx::xrender::FontFace;
using fbx::xrender::FontManager;

namespace {
std::string g_dir;

class NoSystemFonts : public ::testing::Environment {
public:
    void SetUp() override {
        char tmpl[] = "/tmp/fbx-bundled-font-XXXXXX";
        ASSERT_NE(::mkdtemp(tmpl), nullptr);
        g_dir = tmpl;
        std::ofstream(g_dir + "/fonts.conf")
            << "<?xml version=\"1.0\"?>\n<!DOCTYPE fontconfig SYSTEM \"fonts.dtd\">\n"
               "<fontconfig><cachedir>" << g_dir << "/cache</cachedir></fontconfig>\n";
        ::setenv("FONTCONFIG_FILE", (g_dir + "/fonts.conf").c_str(), 1);
        FontManager::init();
    }
    void TearDown() override {
        if (!g_dir.empty()) (void)std::system(("rm -rf '" + g_dir + "'").c_str());
    }
};
}  // namespace

TEST(BundledFont, KoreanTextHasAFontWithoutThePackage) {
    ASSERT_FALSE(FontManager::bundledFontDir().empty()) << "FBX_FONT_DIR should name sdk/xrender/fonts";
    FontFace* ko = FontManager::getHangulFace();
    ASSERT_NE(ko, nullptr) << "Hangul would draw as nothing";
    ASSERT_NE(ko->ft_face_, nullptr);
    EXPECT_STREQ(ko->ft_face_->family_name, "NanumGothic");
    for (const FT_ULong c : {0xAC00UL, 0xD55CUL, 0xAE00UL, 0xD7A3UL})   // 가 한 글 힣
        EXPECT_NE(FT_Get_Char_Index(ko->ft_face_, c), 0u) << std::hex << c;
}

TEST(BundledFont, ItsBoldIsTheBoldFile) {
    FontFace* regular = FontManager::getHangulFace();
    FontFace* bold = FontManager::getHangulFace(true);
    ASSERT_NE(regular, nullptr);
    ASSERT_NE(bold, nullptr);
    EXPECT_NE(bold, regular);
    EXPECT_STREQ(bold->ft_face_->style_name, "Bold");
    EXPECT_TRUE(FontManager::isBold(bold->face_id_));
    EXPECT_NE(FT_Get_Char_Index(bold->ft_face_, 0xD55C), 0u);
}

TEST(BundledFont, KoreanInPanCjkTextToo) {
    // Hangul not marked Korean goes to the pan-CJK face: with no system CJK font, Nanum.
    FontFace* cjk = FontManager::getCjkFace();
    ASSERT_NE(cjk, nullptr);
    EXPECT_NE(FT_Get_Char_Index(cjk->ft_face_, 0xAC00), 0u);
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    ::testing::AddGlobalTestEnvironment(new NoSystemFonts);
    return RUN_ALL_TESTS();
}
