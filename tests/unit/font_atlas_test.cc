// The glyph atlas's distance fields, against FreeType's own (measured to the outline
// itself): close to it, and quick to make.

#include <algorithm>
#include <ctime>
#include <fontconfig/fontconfig.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include <unistd.h>

#include "xrender/font_atlas.h"
#include "xrender/font_manager.h"
#include "xrender/text_shaper.h"

#include <hb-ft.h>

#include FT_MODULE_H

using namespace fbx::xrender;

namespace {

const char* findFont() {
    for (const char* p : {"/usr/local/share/fonts/noto/NotoSans-Regular.ttf", "/usr/local/share/fonts/dejavu/DejaVuSans.ttf"})
        if (std::filesystem::exists(p)) return p;
    return nullptr;
}

}  // namespace

TEST(FontAtlas, DistanceFieldsFollowTheOutline) {
    const char* path = findFont();
    if (!path) GTEST_SKIP() << "no test font";
    FT_Library lib;
    ASSERT_EQ(FT_Init_FreeType(&lib), 0);
    FT_Face face;
    ASSERT_EQ(FT_New_Face(lib, path, 0, &face), 0);
    auto cache = GlyphCache::create();
    for (const char ch : {'o', 'R'}) {
        const FT_UInt g = FT_Get_Char_Index(face, static_cast<FT_ULong>(ch));
        ASSERT_TRUE(cache->addGlyph(face, 1, g));
        const GlyphMetric* m = cache->lookup(1, g);
        ASSERT_TRUE(m && m->width_ > 0);
        const auto& page = cache->getPageBitmap(m->page_);
        const auto ax = static_cast<uint32_t>(std::lround(m->atlas_u_ * GlyphCache::kPageSize));
        const auto ay = static_cast<uint32_t>(std::lround(m->atlas_v_ * GlyphCache::kPageSize));

        // The truth: FreeType's outline SDF at the same size and spread.
        FT_Int spread = GlyphCache::kSdfSpread;
        FT_Property_Set(lib, "sdf", "spread", &spread);
        FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(GlyphCache::kRefSize));
        ASSERT_EQ(FT_Load_Glyph(face, g, FT_LOAD_DEFAULT), 0);
        ASSERT_EQ(FT_Render_Glyph(face->glyph, FT_RENDER_MODE_SDF), 0);
        const FT_Bitmap& t = face->glyph->bitmap;
        // Ours is placed spread pixels outside the plain bitmap; so is FreeType's.
        ASSERT_EQ(static_cast<float>(face->glyph->bitmap_left), m->bearing_x_);
        ASSERT_EQ(static_cast<float>(face->glyph->bitmap_top), m->bearing_y_);
        double err = 0;
        int n = 0;
        for (uint32_t y = 0; y < t.rows && y < static_cast<uint32_t>(m->height_); ++y)
            for (uint32_t x = 0; x < t.width && x < static_cast<uint32_t>(m->width_); ++x) {
                const int truth = t.buffer[static_cast<ptrdiff_t>(y) * t.pitch + x];
                if (truth <= 8 || truth >= 248) continue;   // clamped: beyond the spread
                const int ours = page[(ay + y) * GlyphCache::kPageSize + ax + x];
                err += std::abs(ours - truth);
                ++n;
            }
        ASSERT_GT(n, 100);
        // In pixels at the reference size: 255 levels span 2 x spread pixels.
        const double px = err / n * (2.0 * GlyphCache::kSdfSpread / 255.0);
        std::printf("%c error %.3f px\n", ch, px);
        EXPECT_LT(px, 0.15) << ch;   // a thresholded bitmap (the old way) was off by ~0.5
    }
    FT_Done_Face(face);
    FT_Done_FreeType(lib);
}

#if defined(__has_feature)
#  if __has_feature(address_sanitizer)
constexpr bool kChecked = true;   // a sanitizer build, many times slower
#  else
constexpr bool kChecked = false;
#  endif
#else
constexpr bool kChecked = false;
#endif

TEST(FontAtlas, MakingGlyphsIsQuick) {
    const char* path = findFont();
    if (!path) GTEST_SKIP() << "no test font";
    FT_Library lib;
    ASSERT_EQ(FT_Init_FreeType(&lib), 0);
    FT_Face face;
    ASSERT_EQ(FT_New_Face(lib, path, 0, &face), 0);
    // This thread's CPU time, the best of three (a fresh cache each): what making them costs,
    // not how long the machine took to get round to it. ~115 ms on the iMac, idle; ~175 beside
    // a build (cores shared). The limit catches a slowdown many times over, not noise: on a
    // wall clock against 200 ms, a full suite beside a build failed it at 213.
    const auto cpu = [] {
        timespec t{};
        ::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
        return static_cast<double>(t.tv_sec) * 1e3 + static_cast<double>(t.tv_nsec) / 1e6;
    };
    double ms = 1e9;
    for (int run = 0; run < 3; ++run) {
        auto cache = GlyphCache::create();
        const double t0 = cpu();
        for (int ch = 33; ch < 127; ++ch) cache->addGlyph(face, 1, FT_Get_Char_Index(face, static_cast<FT_ULong>(ch)));
        ms = std::min(ms, cpu() - t0);
    }
    std::printf("94 glyphs in %.1f ms of CPU\n", ms);
    EXPECT_LT(ms, kChecked ? 8000.0 : 600.0);
    FT_Done_Face(face);
    FT_Done_FreeType(lib);
}

TEST(FontAtlas, GlyphsNeverShareSpace) {
    // A Korean page fills more than a page of the atlas. The row height used to be lost
    // when a page turned out full, and later glyphs were packed over earlier ones.
    const char* path = "/usr/local/share/fonts/nanum/NanumGothic.ttf";
    if (!std::filesystem::exists(path)) GTEST_SKIP() << "no CJK font";
    FT_Library lib;
    ASSERT_EQ(FT_Init_FreeType(&lib), 0);
    FT_Face face;
    ASSERT_EQ(FT_New_Face(lib, path, 0, &face), 0);
    auto cache = GlyphCache::create();
    ASSERT_TRUE(cache);
    std::vector<uint32_t> ids;
    for (uint32_t g = 1; g < static_cast<uint32_t>(face->num_glyphs) && cache->getPageCount() < 3; ++g) {
        ASSERT_TRUE(cache->addGlyph(face, 1, g));
        ids.push_back(g);
    }
    EXPECT_GE(cache->getPageCount(), 2u);
    struct Box { uint32_t page; float x0, y0, x1, y1; };
    std::vector<Box> boxes;
    for (uint32_t g : ids) {
        const GlyphMetric* m = cache->lookup(1, g);
        ASSERT_NE(m, nullptr);
        if (m->width_ == 0) continue;
        boxes.push_back({m->page_, m->atlas_u_, m->atlas_v_, m->atlas_u2_, m->atlas_v2_});
    }
    // Sweep by page and left edge: neighbours only.
    std::sort(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) { return a.page != b.page ? a.page < b.page : a.y0 < b.y0; });
    size_t overlaps = 0;
    for (size_t i = 0; i < boxes.size(); ++i)
        for (size_t j = i + 1; j < boxes.size() && boxes[j].page == boxes[i].page && boxes[j].y0 < boxes[i].y1; ++j)
            if (boxes[j].x0 < boxes[i].x1 && boxes[i].x0 < boxes[j].x1 && boxes[j].y0 < boxes[i].y1 && boxes[i].y0 < boxes[j].y1) ++overlaps;
    EXPECT_EQ(overlaps, 0u);
    FT_Done_Face(face);
    FT_Done_FreeType(lib);
}

TEST(TextShaper, NumbersInRightToLeftTextReadLeftToRight) {
    // wikipedia.org's Persian article count came out with its digits backwards: a right to
    // left run's numbers keep their own order (the bidi algorithm's weak types).
    const char* path = nullptr;
    for (const char* p : {"/usr/local/share/fonts/dejavu/DejaVuSans.ttf", "/usr/local/share/fonts/noto/NotoSansHebrew-Regular.ttf"})
        if (std::filesystem::exists(p)) { path = p; break; }
    if (!path) GTEST_SKIP() << "no font with Hebrew";
    FT_Library lib;
    ASSERT_EQ(FT_Init_FreeType(&lib), 0);
    FT_Face face;
    ASSERT_EQ(FT_New_Face(lib, path, 0, &face), 0);
    FT_Set_Pixel_Sizes(face, 0, 48);
    hb_font_t* font = hb_ft_font_create(face, nullptr);
    const FT_UInt one = FT_Get_Char_Index(face, '1'), two = FT_Get_Char_Index(face, '2'), alef = FT_Get_Char_Index(face, 0x05D0);
    if (!one || !two || !alef) GTEST_SKIP() << "font lacks the glyphs";
    const auto glyphs = TextShaper::getInstance().shapeText("\xD7\x90 12", font, 1, nullptr, 0);   // alef, space, "12"
    std::vector<uint32_t> ids;
    for (const ShapedGlyph& g : glyphs) ids.push_back(g.glyph_index_);
    const auto at = [&](uint32_t id) { return std::find(ids.begin(), ids.end(), id) - ids.begin(); };
    EXPECT_LT(at(one), at(two));     // "12", not "21"
    EXPECT_LT(at(two), at(alef));    // and the Hebrew to the right of it
    hb_font_destroy(font);
    FT_Done_Face(face);
    FT_Done_FreeType(lib);
}

TEST(FontManager, ItalicWithoutAnItalicFaceIsSlanted) {
    // megabox.co.kr's italic Korean stood upright: Hangul fonts have no italic, and
    // browsers slant the upright one. Its fallback's italic is the same font, slanted.
    FontManager::init();
    FontFace* upright = FontManager::getHangulFace();
    if (!upright) GTEST_SKIP() << "no Korean font";
    FontFace* slanted = FontManager::getHangulFace(false, true);
    ASSERT_NE(slanted, nullptr);
    ASSERT_NE(slanted, upright);
    EXPECT_FALSE(FontManager::isItalic(upright->face_id_));
    EXPECT_TRUE(FontManager::isItalic(slanted->face_id_));
    // 'ㅣ' (a vertical stroke): its top leans right of its foot, so the slanted glyph is wider.
    const auto width = [](FontFace* f) {
        FT_Load_Glyph(f->ft_face_, FT_Get_Char_Index(f->ft_face_, 0x3163), FT_LOAD_DEFAULT);
        FT_Render_Glyph(f->ft_face_->glyph, FT_RENDER_MODE_NORMAL);
        return f->ft_face_->glyph->bitmap.width;
    };
    EXPECT_GT(width(slanted), width(upright) + 3);
}

// A machine without an emoji font: looked for once, not at every glyph drawn (the login
// screen spent a tenth of a CPU on it, and a sandboxed app was refused the files each time).
TEST(FontManager, AMissingEmojiFontIsLookedForOnce) {
    if (!std::filesystem::exists("/usr/local/share/fonts/dejavu/DejaVuSans.ttf")) GTEST_SKIP() << "no test font";
    const auto conf = std::filesystem::temp_directory_path() / ("fbx-no-emoji-" + std::to_string(::getpid()) + ".conf");
    std::ofstream(conf) << "<?xml version=\"1.0\"?><!DOCTYPE fontconfig SYSTEM \"fonts.dtd\">"
                           "<fontconfig><dir>/usr/local/share/fonts/dejavu</dir></fontconfig>";
    const char* was = std::getenv("FONTCONFIG_FILE");
    const std::string old = was ? was : "";
    FontManager::cleanup();
    ::setenv("FONTCONFIG_FILE", conf.c_str(), 1);
    // Made here: fontconfig may keep what it read first, after the other tests.
    FcConfig* only = FcConfigCreate();
    ASSERT_TRUE(FcConfigParseAndLoad(only, reinterpret_cast<const FcChar8*>(conf.c_str()), FcTrue));
    ASSERT_TRUE(FcConfigBuildFonts(only));
    ASSERT_TRUE(FcConfigSetCurrent(only));
    FcConfigDestroy(only);   // (the current one's held by fontconfig)
    FontManager::init();

    testing::internal::CaptureStderr();
    for (int i = 0; i < 5; ++i) EXPECT_EQ(FontManager::getEmojiFace(), nullptr);
    const std::string said = testing::internal::GetCapturedStderr();
    size_t times = 0;
    for (size_t at = 0; (at = said.find("no emoji font", at)) != std::string::npos; ++at) ++times;
    EXPECT_EQ(times, 1u);

    FontManager::cleanup();
    if (was) ::setenv("FONTCONFIG_FILE", old.c_str(), 1);
    else ::unsetenv("FONTCONFIG_FILE");
    FontManager::init();
    std::filesystem::remove(conf);
}
