// Regression tests for the SVG rasterizer. These lock in the behaviour that
// replaced the old placeholder stub (which filled every pixel with an opaque
// dark box regardless of geometry — the cause of "icons render as blank/dark
// boxes"). The assertions below fail if anyone re-stubs the engine.
#include "xrender/svg_engine.h"
#include <gtest/gtest.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using fbx::xrender::SvgEngine;

namespace {

// Alpha of pixel (x,y) in a decoded RGBA8 image.
uint8_t alphaAt(const fbx::xrender::ImageData& img, uint32_t x, uint32_t y) {
    return img.pixels_[(y * img.width_ + x) * 4 + 3];
}
struct Px { uint8_t r, g, b, a; };
Px pixel(const fbx::xrender::ImageData& img, uint32_t x, uint32_t y) {
    size_t i = (y * img.width_ + x) * 4;
    return {img.pixels_[i], img.pixels_[i+1], img.pixels_[i+2], img.pixels_[i+3]};
}

// The gradient-stroked "X" brand logo.
constexpr const char* kLogoSvg =
    R"SVG(<svg viewBox="0 0 100 100" xmlns="http://www.w3.org/2000/svg">
    <defs><linearGradient id="g" x1="0%" y1="0%" x2="100%" y2="100%">
      <stop offset="0%" style="stop-color:#ffffff;stop-opacity:1"/>
      <stop offset="100%" style="stop-color:#0078d7;stop-opacity:1"/>
    </linearGradient></defs>
    <path d="M20 20 L80 80 M80 20 L20 80" stroke="url(#g)" stroke-width="12"
          stroke-linecap="round"/></svg>)SVG";

// A rounded-rect gradient tile with a white plus glyph (an app-icon shape).
constexpr const char* kIconSvg =
    R"SVG(<svg viewBox="0 0 100 100" xmlns="http://www.w3.org/2000/svg">
    <defs><linearGradient id="g" x1="0%" y1="0%" x2="100%" y2="100%">
      <stop offset="0%" style="stop-color:#00aa55;stop-opacity:1"/>
      <stop offset="100%" style="stop-color:#000000;stop-opacity:1"/>
    </linearGradient></defs>
    <rect width="100" height="100" rx="22" fill="url(#g)"/>
    <path d="M45 30 L55 30 L55 45 L70 45 L70 55 L55 55 L55 70 L45 70 L45 55 L30 55 L30 45 L45 45 Z"
          fill="white"/></svg>)SVG";

// The stub filled the entire canvas opaque; a real rasterizer of an "X" stroke
// leaves the corners transparent. This is the core anti-regression guard.
TEST(SvgEngine, StrokedLogoHasTransparentCornersAndOpaqueCenter) {
    auto r = SvgEngine::decode(kLogoSvg, 32, 32);
    ASSERT_TRUE(r.has_value());
    const auto& img = r.value();
    ASSERT_EQ(img.width_, 32u);
    ASSERT_EQ(img.height_, 32u);

    // The four corners are outside the X stroke → transparent.
    EXPECT_EQ(alphaAt(img, 0, 0), 0);
    EXPECT_EQ(alphaAt(img, 31, 0), 0);
    EXPECT_EQ(alphaAt(img, 0, 31), 0);
    EXPECT_EQ(alphaAt(img, 31, 31), 0);

    // The strokes cross at the centre → opaque.
    EXPECT_GT(alphaAt(img, 16, 16), 200);

    // Not a uniform fill: there must be a healthy mix of transparent and opaque.
    int opaque = 0, clear = 0;
    for (uint32_t y = 0; y < img.height_; ++y)
        for (uint32_t x = 0; x < img.width_; ++x)
            (alphaAt(img, x, y) > 200 ? opaque : clear) += 1;
    EXPECT_GT(opaque, 40);
    EXPECT_GT(clear, 200); // most of the frame is background for a thin X
}

TEST(SvgEngine, RoundedRectHasTransparentCornersAndSolidBody) {
    auto r = SvgEngine::decode(kIconSvg, 32, 32);
    ASSERT_TRUE(r.has_value());
    const auto& img = r.value();

    // rx=22 rounds the corners away → corner pixels transparent.
    EXPECT_EQ(alphaAt(img, 0, 0), 0);
    EXPECT_EQ(alphaAt(img, 31, 31), 0);
    // Body is filled.
    EXPECT_GT(alphaAt(img, 16, 16), 200);
    EXPECT_GT(alphaAt(img, 8, 8), 200);
}

TEST(SvgEngine, LinearGradientVariesAcrossTheTile) {
    auto r = SvgEngine::decode(kIconSvg, 32, 32);
    ASSERT_TRUE(r.has_value());
    const auto& img = r.value();
    // Top-left stop is bright green (#00aa55), bottom-right fades to black.
    Px tl = pixel(img, 6, 6);
    Px br = pixel(img, 26, 26);
    // The green channel should be clearly brighter near the first stop than the
    // last — proving the gradient is actually sampled, not a flat fill.
    EXPECT_GT(tl.g, br.g + 30);
}

TEST(SvgEngine, DecodesAtMultipleTargetSizes) {
    for (uint32_t s : {16u, 24u, 64u, 128u}) {
        auto r = SvgEngine::decode(kIconSvg, s, s);
        ASSERT_TRUE(r.has_value()) << "size " << s;
        EXPECT_EQ(r->width_, s);
        EXPECT_EQ(r->pixels_.size(), (size_t)s * s * 4);
        EXPECT_GT(alphaAt(r.value(), s/2, s/2), 200) << "center opaque at " << s;
    }
}

// A drawing 100 a side with one shape in red on nothing.
std::string one(const std::string& shape) {
    return "<svg viewBox=\"0 0 100 100\" xmlns=\"http://www.w3.org/2000/svg\">" + shape + "</svg>";
}
fbx::xrender::ImageData drawn(const std::string& svg, uint32_t size = 100) {
    auto r = SvgEngine::decode(svg, size, size);
    EXPECT_TRUE(r.has_value());
    return r.value_or(fbx::xrender::ImageData{});
}

// These were passed over without a word: an icon using one lost that part.
TEST(SvgEngine, CirclesEllipsesPolygonsAndLinesAreDrawn) {
    auto circle = drawn(one("<circle cx=\"50\" cy=\"50\" r=\"30\" fill=\"#ff0000\"/>"));
    EXPECT_EQ(pixel(circle, 50, 50).r, 255);
    EXPECT_GT(alphaAt(circle, 50, 25), 200);
    EXPECT_EQ(alphaAt(circle, 50, 10), 0);
    EXPECT_EQ(alphaAt(circle, 25, 25), 0) << "a circle, not its box";

    auto ellipse = drawn(one("<ellipse cx=\"50\" cy=\"50\" rx=\"40\" ry=\"10\" fill=\"red\"/>"));
    EXPECT_GT(alphaAt(ellipse, 15, 50), 200);
    EXPECT_EQ(alphaAt(ellipse, 50, 30), 0);

    auto polygon = drawn(one("<polygon points=\"50,10 90,90 10,90\" fill=\"red\"/>"));
    EXPECT_GT(alphaAt(polygon, 50, 70), 200);
    EXPECT_EQ(alphaAt(polygon, 15, 20), 0);

    auto polyline = drawn(one("<polyline points=\"10,50 50,50 50,90\" fill=\"none\" stroke=\"red\" stroke-width=\"6\"/>"));
    EXPECT_GT(alphaAt(polyline, 30, 50), 200);
    EXPECT_GT(alphaAt(polyline, 50, 70), 200);
    EXPECT_EQ(alphaAt(polyline, 30, 70), 0) << "not filled, not closed";

    auto line = drawn(one("<line x1=\"10\" y1=\"20\" x2=\"90\" y2=\"20\" stroke=\"red\" stroke-width=\"8\"/>"));
    EXPECT_GT(alphaAt(line, 50, 20), 200);
    EXPECT_EQ(alphaAt(line, 50, 40), 0);
}

TEST(SvgEngine, AGroupMovesTurnsAndColoursWhatIsInIt) {
    auto moved = drawn(one("<g transform=\"translate(50 0)\" fill=\"#00ff00\"><rect width=\"20\" height=\"20\"/></g>"
                           "<rect y=\"60\" width=\"20\" height=\"20\" fill=\"red\"/>"));
    EXPECT_EQ(alphaAt(moved, 10, 10), 0);
    EXPECT_EQ(pixel(moved, 60, 10).g, 255) << "the group's fill";
    EXPECT_EQ(pixel(moved, 60, 10).r, 0);
    EXPECT_EQ(pixel(moved, 10, 70).r, 255) << "after the group ends, nothing of it is left";

    auto turned = drawn(one("<rect x=\"45\" y=\"10\" width=\"10\" height=\"30\" fill=\"red\" transform=\"rotate(90 50 50)\"/>"));
    EXPECT_EQ(alphaAt(turned, 50, 25), 0);
    EXPECT_GT(alphaAt(turned, 75, 50), 200);

    auto scaled = drawn(one("<g transform=\"translate(20,20) scale(2)\"><circle cx=\"15\" cy=\"15\" r=\"10\" fill=\"red\"/></g>"));
    EXPECT_GT(alphaAt(scaled, 50, 50), 200);
    EXPECT_GT(alphaAt(scaled, 50, 66), 200);
    EXPECT_EQ(alphaAt(scaled, 50, 75), 0);
}

TEST(SvgEngine, CapsJoinsAndTheEvenOddRuleAreKept) {
    // A line's end is cut square where it ends unless it is to be round.
    auto butt = drawn(one("<path d=\"M20 50 H80\" stroke=\"red\" stroke-width=\"20\"/>"));
    EXPECT_EQ(alphaAt(butt, 14, 50), 0);
    auto round = drawn(one("<path d=\"M20 50 H80\" stroke=\"red\" stroke-width=\"20\" stroke-linecap=\"round\"/>"));
    EXPECT_GT(alphaAt(round, 14, 50), 200);

    const std::string rings = "<path d=\"M10 10 H90 V90 H10 Z M30 30 H70 V70 H30 Z\" fill=\"red\"";
    EXPECT_GT(alphaAt(drawn(one(rings + "/>")), 50, 50), 200);
    EXPECT_EQ(alphaAt(drawn(one(rings + " fill-rule=\"evenodd\"/>")), 50, 50), 0);
}

TEST(SvgEngine, WhatIsInDefsIsNotDrawn) {
    auto img = drawn(one("<defs><rect width=\"100\" height=\"100\" fill=\"red\"/></defs>"));
    EXPECT_EQ(alphaAt(img, 50, 50), 0);
}

// A gradient from a colour to see-through black: half way the colour is half as
// strong and half as dark, SVG's way (the two mixed apart), as the icons are drawn.
TEST(SvgEngine, AGradientToASeeThroughStopMixesColourAndOpacityApart) {
    auto img = drawn(one("<defs><linearGradient id=\"g\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"0\">"
                         "<stop offset=\"0\" stop-color=\"#ffffff\"/>"
                         "<stop offset=\"1\" stop-color=\"#000000\" stop-opacity=\"0\"/></linearGradient></defs>"
                         "<rect width=\"100\" height=\"100\" fill=\"url(#g)\"/>"));
    const Px mid = pixel(img, 50, 50);
    EXPECT_NEAR(mid.a, 128, 6);
    EXPECT_NEAR(mid.r, 128, 10);
}

TEST(SvgEngine, ADrawingWiderThanTallIsFittedWholeNotStretched) {
    auto img = drawn("<svg viewBox=\"0 0 200 100\" xmlns=\"http://www.w3.org/2000/svg\">"
                     "<rect width=\"200\" height=\"100\" fill=\"red\"/></svg>");
    EXPECT_EQ(alphaAt(img, 50, 10), 0);
    EXPECT_GT(alphaAt(img, 5, 50), 200);
    EXPECT_GT(alphaAt(img, 95, 50), 200);
}

TEST(SvgEngine, SaysWhatItDoesNotDraw) {
    EXPECT_TRUE(SvgEngine::unsupported(kIconSvg).empty());
    EXPECT_TRUE(SvgEngine::unsupported(kLogoSvg).empty());
    const auto text = SvgEngine::unsupported(one("<text x=\"1\" y=\"9\">a</text><rect width=\"9\" height=\"9\"/>"));
    ASSERT_EQ(text.size(), 1u);
    EXPECT_EQ(text[0], "<text>");
    const auto clipped = SvgEngine::unsupported(one("<rect width=\"9\" height=\"9\" clip-path=\"url(#c)\" fill=\"teal\"/>"));
    EXPECT_EQ(clipped.size(), 2u) << "the clipping and the colour's name";
    const auto radial = SvgEngine::unsupported(
        one("<defs><radialGradient id=\"r\"><stop offset=\"0\"/></radialGradient></defs><rect width=\"9\" height=\"9\" fill=\"url(#r)\"/>"));
    EXPECT_FALSE(radial.empty());
}

// Every icon and branding drawing in the tree is drawn whole: one that uses what
// the engine leaves out would lose that part with no error anywhere. (Built without
// the apps beside it, there are none to look at.)
TEST(SvgEngine, EveryIconInTheTreeIsDrawnWhole) {
    namespace fs = std::filesystem;
    const char* source = std::getenv("FBX_SOURCE");
    if (!source || !*source) GTEST_SKIP() << "FBX_SOURCE isn't set";
    std::error_code ec;
    std::vector<fs::path> files;
    for (const char* dir : {"apps", "core/xshell/Resources"}) {
        const fs::path root = fs::path(source) / dir;
        if (!fs::is_directory(root, ec)) continue;
        for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
            if (ec) break;
            const fs::path& p = it->path();
            if (p.filename() == ".git" || p.filename() == "tests") { it.disable_recursion_pending(); continue; }
            if (p.extension() == ".svg" && p.string().find("/Resources/") != std::string::npos) files.push_back(p);
        }
    }
    int checked = 0;
    for (const fs::path& p : files) {
        std::ifstream f(p);
        const std::string svg((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        std::string left;
        for (const auto& what : SvgEngine::unsupported(svg)) left += (left.empty() ? "" : ", ") + what;
        EXPECT_TRUE(left.empty()) << p.string() << " uses what isn't drawn: " << left;
        auto img = SvgEngine::decode(svg, 32, 32);
        ASSERT_TRUE(img.has_value()) << p.string();
        size_t seen = 0;
        for (size_t i = 3; i < img->pixels_.size(); i += 4) seen += img->pixels_[i] != 0;
        EXPECT_GT(seen, 32u) << p.string() << " comes out empty";
        ++checked;
    }
    if (fs::is_directory(fs::path(source) / "apps", ec)) EXPECT_GT(checked, 10);
}

} // namespace
