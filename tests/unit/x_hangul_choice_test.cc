// The desktop's font, as chosen in Settings > Appearance (shared/desktop_font.h): X Hangul
// for Korean text when chosen and its files are found; the standard (here the desktop's own
// NanumGothic: fontconfig is given no fonts, as in bundled_font_test) when it isn't chosen,
// and when it's chosen but the files aren't there; and X Hangul for Korean and English: the
// desktop's text in it, what it hasn't from the standard face. Run once for each $FBX_TEST_CHOICE:
// "found", "missing", "none", "all", "round" and "serif" (all, in that style), "partial" (each its own process: the choice is read
// once; "all" with the system's fonts, for a standard face to be had).
#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include <unistd.h>

#include "xrender/font_manager.h"
#include "xrender/font_atlas.h"
#include "xrender/text_shaper.h"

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

// Korean and English, in one of the styles; Korean alone in X Hangul too ("partial": Round chosen,
// only the plain one's files there).
bool all() { return choice() == "all" || choice() == "round" || choice() == "serif"; }
bool xHangul() { return all() || choice() == "found" || choice() == "partial"; }
std::string family() { return choice() == "round" ? "X Hangul Round" : choice() == "serif" ? "X Hangul Serif" : "X Hangul"; }

class Chosen : public ::testing::Environment {
public:
    void SetUp() override {
        char tmpl[] = "/tmp/fbx-x-hangul-choice-XXXXXX";
        ASSERT_NE(::mkdtemp(tmpl), nullptr);
        g_dir = tmpl;
        std::ofstream(g_dir + "/fonts.conf")
            << "<?xml version=\"1.0\"?>\n<!DOCTYPE fontconfig SYSTEM \"fonts.dtd\">\n"
               "<fontconfig><cachedir>" << g_dir << "/cache</cachedir></fontconfig>\n";
        if (!all()) ::setenv("FONTCONFIG_FILE", (g_dir + "/fonts.conf").c_str(), 1);
        ::setenv("XDG_DATA_HOME", (g_dir + "/data").c_str(), 1);
        if (choice() != "none") {
            std::filesystem::create_directories(g_dir + "/data/freebsdx/desktop");
            std::ofstream(g_dir + "/data/freebsdx/desktop/desktop-font") 
                << (all() ? "x-hangul-all" : "x-hangul")
                << (choice() == "round" || choice() == "partial" ? " round" : choice() == "serif" ? " serif" : "") << "\n";
        }
        if (choice() == "partial") {
            const char* files = std::getenv("FBX_XHANGUL_DIR");
            ASSERT_NE(files, nullptr);
            std::filesystem::create_directories(g_dir + "/plain");
            for (const char* f : {"XHangul-Regular.ttf", "XHangul-Bold.ttf", "XHangulMono-Regular.ttf", "XHangulMono-Bold.ttf"})
                std::filesystem::create_symlink(std::string(files) + "/" + f, g_dir + "/plain/" + f);
            ::setenv("FBX_XHANGUL_DIR", (g_dir + "/plain").c_str(), 1);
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
    if (xHangul()) EXPECT_EQ(familyOf(k), family());
    else EXPECT_EQ(familyOf(k), "NanumGothic") << "not chosen, or not found: the standard";
}

TEST(XHangulChoice, BoldKoreanTextGetsItsBold) {
    FontFace* b = FontManager::getHangulFace(true);
    ASSERT_NE(b, nullptr);
    if (xHangul()) {
        EXPECT_EQ(familyOf(b), family());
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
    EXPECT_NE(familyOf(c), family());
}

// For Korean and English: the default family's text in X Hangul at each weight; monospace as it
// was; the standard face kept beside it; and a letter X Hangul hasn't (Cyrillic) drawn from it.
TEST(XHangulChoice, AllTheDesktopsText) {
    using fbx::xrender::FontStyle;
    using fbx::xrender::FontWeight;
    if (!all()) {
        // The standard untouched: nothing in X Hangul but Korean (if chosen), no faces beside.
        (void)FontManager::getFace("", FontWeight::Regular, FontStyle::Normal);
        EXPECT_FALSE(FontManager::textInXHangul());
        EXPECT_EQ(FontManager::standardFace(FontWeight::Regular, false), nullptr);
        if (FontFace* r = FontManager::getFace("", FontWeight::Regular, FontStyle::Normal))
            EXPECT_NE(familyOf(r), family());
        return;
    }
    FontFace* regular = FontManager::getFace("", FontWeight::Regular, FontStyle::Normal);
    ASSERT_NE(regular, nullptr);
    EXPECT_TRUE(FontManager::textInXHangul());
    EXPECT_EQ(familyOf(regular), family());
    EXPECT_EQ(styleOf(regular), "Regular");
    EXPECT_EQ(styleOf(FontManager::getFace("", FontWeight::Bold, FontStyle::Normal)), "Bold");
    EXPECT_EQ(styleOf(FontManager::getFace("", FontWeight::SemiBold, FontStyle::Normal)), "Bold");
    EXPECT_EQ(styleOf(FontManager::getFace("", FontWeight::Light, FontStyle::Normal)), "Light");
    if (FontFace* mono = FontManager::getFace("monospace", FontWeight::Regular, FontStyle::Normal))
        EXPECT_NE(familyOf(mono), family());
    FontFace* standard = FontManager::standardFace(FontWeight::Regular, false);
    ASSERT_NE(standard, nullptr);
    EXPECT_NE(familyOf(standard), family());
}

// Italic text keeps the standard italic: X Hangul has none, and an upright one won't do.
TEST(XHangulChoice, ItalicTextKeepsTheStandardItalic) {
    using fbx::xrender::FontStyle;
    using fbx::xrender::FontWeight;
    FontFace* italic = FontManager::getFace("", FontWeight::Regular, FontStyle::Italic);
    if (!italic) GTEST_SKIP() << "no default face here";
    EXPECT_NE(familyOf(italic), family());
    EXPECT_TRUE(FontManager::isItalic(italic->face_id_));
}

// Clocks, timers and columns of figures: X Hangul's digits are all one width, at each weight.
TEST(XHangulChoice, DigitsAreOneWidth) {
    if (!all()) GTEST_SKIP() << "X Hangul isn't the desktop's text here";
    using fbx::xrender::FontStyle;
    using fbx::xrender::FontWeight;
    for (const FontWeight w : {FontWeight::Light, FontWeight::Regular, FontWeight::Bold}) {
        FontFace* f = FontManager::getFace("", w, FontStyle::Normal);
        ASSERT_NE(f, nullptr);
        auto& shaper = fbx::xrender::TextShaper::getInstance();
        const float zero = shaper.shapeText("0", f->hb_font_, f->face_id_, nullptr, 0).at(0).x_advance_;
        for (const char* d : {"1", "2", "3", "4", "5", "6", "7", "8", "9"})
            EXPECT_EQ(shaper.shapeText(d, f->hb_font_, f->face_id_, nullptr, 0).at(0).x_advance_, zero) << d << " at " << static_cast<int>(w);
        // (and no kerning between them)
        const auto row = shaper.shapeText("1010", f->hb_font_, f->face_id_, nullptr, 0);
        for (const auto& g : row) EXPECT_EQ(g.x_advance_, zero);
    }
}

// What X Hangul hasn't comes from the standard face, on the same line: Ω (Greek) beside A,
// both on the baseline, nothing moved up or down.
TEST(XHangulChoice, AMixedLineKeepsItsBaseline) {
    if (!all()) GTEST_SKIP() << "X Hangul isn't the desktop's text here";
    using fbx::xrender::FontStyle;
    using fbx::xrender::FontWeight;
    FontFace* regular = FontManager::getFace("", FontWeight::Regular, FontStyle::Normal);
    FontFace* standard = FontManager::standardFace(FontWeight::Regular, false);
    ASSERT_NE(regular, nullptr);
    ASSERT_NE(standard, nullptr);
    ASSERT_EQ(FT_Get_Char_Index(regular->ft_face_, 0x03A9), 0u) << "X Hangul has Ω now: pick another letter";
    if (FT_Get_Char_Index(standard->ft_face_, 0x03A9) == 0) GTEST_SKIP() << "the standard face hasn't Greek";
    const auto mixed = fbx::xrender::TextShaper::getInstance().shapeText("AΩA", regular->hb_font_, regular->face_id_, nullptr, 0);
    ASSERT_EQ(mixed.size(), 3u);
    EXPECT_EQ(mixed[0].face_id_, regular->face_id_);
    EXPECT_EQ(mixed[1].face_id_, standard->face_id_);
    EXPECT_NE(mixed[1].glyph_index_, 0u);
    for (const auto& g : mixed) {
        EXPECT_EQ(g.y_offset_, 0.0f);
        EXPECT_EQ(g.y_advance_, 0.0f);
    }
}

// Another family's text doesn't take what it lacks from the standard sans: a monospace or serif
// line missing a letter gets what it got before the choice, never by way of standardFaceFor.
TEST(XHangulChoice, AnotherFamilysTextIsLeftAlone) {
    if (!all()) GTEST_SKIP() << "X Hangul isn't the desktop's text here";
    using fbx::xrender::FontStyle;
    using fbx::xrender::FontWeight;
    FontFace* regular = FontManager::getFace("", FontWeight::Regular, FontStyle::Normal);
    ASSERT_NE(regular, nullptr);
    EXPECT_NE(FontManager::standardFaceFor(static_cast<uint32_t>(regular->face_id_)), nullptr);
    for (const char* family : {"serif", "monospace"}) {
        FontFace* other = FontManager::getFace(family, FontWeight::Regular, FontStyle::Normal);
        if (!other || other == regular) continue;
        EXPECT_EQ(FontManager::standardFaceFor(static_cast<uint32_t>(other->face_id_)), nullptr) << family;
    }
    if (FontFace* italic = FontManager::getFace("", FontWeight::Regular, FontStyle::Italic); italic && italic != regular)
        EXPECT_EQ(FontManager::standardFaceFor(static_cast<uint32_t>(italic->face_id_)), nullptr) << "italic";
}

// X Hangul Mono, asked for by name (Terminal), whatever the desktop's font is: a letter half
// its em, a syllable the whole of it; its Bold a file of its own; italic it slanted, as wide;
// its files not there, the standard monospace face itself.
TEST(XHangulChoice, MonoByItsName) {
    using fbx::xrender::FontStyle;
    using fbx::xrender::FontWeight;
    FontFace* standard = FontManager::getFace("monospace", FontWeight::Regular, FontStyle::Normal);
    FontFace* mono = FontManager::getFace(FontManager::kXHangulMono, FontWeight::Regular, FontStyle::Normal);
    EXPECT_EQ(FontManager::hasXHangulMono(), choice() != "missing");
    if (choice() == "missing") {
        EXPECT_EQ(mono, standard);
        return;
    }
    ASSERT_NE(mono, nullptr);
    EXPECT_EQ(familyOf(mono), "X Hangul Mono");
    const auto advance = [](FontFace* f, FT_ULong c) {
        EXPECT_EQ(FT_Load_Char(f->ft_face_, c, FT_LOAD_NO_SCALE), 0);
        return static_cast<double>(f->ft_face_->glyph->advance.x) / f->ft_face_->units_per_EM;
    };
    for (FT_ULong c : {FT_ULong{'i'}, FT_ULong{'M'}, FT_ULong{'0'}, FT_ULong{' '}, FT_ULong{0xE9}}) EXPECT_DOUBLE_EQ(advance(mono, c), 0.5) << c;
    for (FT_ULong c : {FT_ULong{0xAC00}, FT_ULong{0xD7A3}}) EXPECT_DOUBLE_EQ(advance(mono, c), 1.0) << c;
    FontFace* bold = FontManager::getFace(FontManager::kXHangulMono, FontWeight::Bold, FontStyle::Normal);
    ASSERT_NE(bold, nullptr);
    EXPECT_NE(bold, mono);
    EXPECT_EQ(familyOf(bold), "X Hangul Mono");
    EXPECT_EQ(styleOf(bold), "Bold");
    EXPECT_DOUBLE_EQ(advance(bold, 'M'), 0.5);
    for (FontWeight w : {FontWeight::Regular, FontWeight::Bold}) {
        FontFace* italic = FontManager::getFace(FontManager::kXHangulMono, w, FontStyle::Italic);
        ASSERT_NE(italic, nullptr);
        EXPECT_EQ(familyOf(italic), "X Hangul Mono");
        EXPECT_TRUE(FontManager::isItalic(italic->face_id_));
        for (const auto& g : fbx::xrender::TextShaper::getInstance().shapeText("Mi", italic->hb_font_, italic->face_id_, nullptr, 0))
            EXPECT_NEAR(g.x_advance_, fbx::xrender::GlyphCache::kRefSize / 2.0, 0.51);   // (a cell)
    }
}
