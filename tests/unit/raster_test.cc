// The CPU rasterizer alone (xrender/raster.h): what an app's canvas stands on.

#include <gtest/gtest.h>

#include <cmath>

#include "xrender/raster.h"

using namespace fbx::raster;

namespace {

const uint8_t* at(const Raster& r, uint32_t x, uint32_t y) { return &r.rgba[(static_cast<size_t>(y) * r.width + x) * 4]; }

double area(const Canvas& c) {   // its alpha, summed
    double sum = 0;
    for (size_t i = 3; i < c.pixels().size(); i += 4) sum += c.pixels()[i];
    return sum;
}

Paint solid(Color c) { return Paint{c, nullptr, 1}; }

}  // namespace

TEST(Raster, HalfAPixelIsHalfCovered) {
    Canvas c(4, 4);
    c.fill({{{1.5f, 1}, {3, 1}, {3, 3}, {1.5f, 3}}}, false, solid({255, 0, 0, 255}));
    const Raster r = c.toRaster();
    EXPECT_EQ(at(r, 0, 1)[3], 0);
    EXPECT_NEAR(at(r, 1, 1)[3], 128, 1);
    EXPECT_EQ(at(r, 1, 1)[0], 255);   // (straight colour: not darkened by its alpha)
    EXPECT_EQ(at(r, 2, 2)[3], 255);
    EXPECT_NEAR(area(c), 3, 0.02);
}

TEST(Raster, EvenOddLeavesAHoleNonZeroDoesnt) {
    const Contours nested{{{0, 0}, {10, 0}, {10, 10}, {0, 10}}, {{3, 3}, {7, 3}, {7, 7}, {3, 7}}};
    Canvas holed(10, 10), whole(10, 10);
    holed.fill(nested, true, solid({0, 0, 0, 255}));
    whole.fill(nested, false, solid({0, 0, 0, 255}));
    EXPECT_NEAR(area(holed), 84, 0.1);
    EXPECT_NEAR(area(whole), 100, 0.1);
}

TEST(Raster, NothingIsDrawnOutsideTheClip) {
    Canvas c(10, 10);
    c.setClip(2, 2, 3, 3);
    c.fillRect(0, 0, 10, 10, {0, 0, 0, 255});
    EXPECT_NEAR(area(c), 9, 0.01);
    c.resetClip();
    c.fillRect(0, 0, 10, 10, {0, 0, 0, 255});
    EXPECT_NEAR(area(c), 100, 0.01);
}

TEST(Raster, CirclesHaveTheirArea) {
    for (const float radius : {3.0f, 12.0f, 28.0f}) {
        Canvas c(64, 64);
        c.fill(ellipse(32, 32, radius, radius, 1), false, solid({0, 0, 0, 255}));
        const double want = 3.14159265 * radius * radius;
        EXPECT_NEAR(area(c), want, want * 0.01) << radius;
    }
}

TEST(Raster, CurvesEndWhereTheyShouldAndKeepToTheirPath) {
    std::vector<Point> line{{0, 0}};
    appendQuadratic(line, {0, 0}, {50, 100}, {100, 0}, 1);
    EXPECT_GT(line.size(), 5u);
    EXPECT_FLOAT_EQ(line.back().x, 100);
    EXPECT_FLOAT_EQ(line.back().y, 0);
    float top = 0;
    for (const Point& p : line) top = std::max(top, p.y);
    EXPECT_NEAR(top, 50, 0.5);   // (half way to its control point)

    line = {{0, 0}};
    appendCubic(line, {0, 0}, {0, 40}, {100, 40}, {100, 0}, 1);
    EXPECT_FLOAT_EQ(line.back().x, 100);
    top = 0;
    for (const Point& p : line) top = std::max(top, p.y);
    EXPECT_NEAR(top, 30, 0.5);

    // More points when it's shown bigger.
    std::vector<Point> big{{0, 0}};
    appendCubic(big, {0, 0}, {0, 40}, {100, 40}, {100, 0}, 8);
    EXPECT_GT(big.size(), line.size());
}

TEST(Raster, AnArcAsSvgGivesIt) {
    // Half a circle of radius 50 about (50, 0), one way round and the other.
    for (const bool sweep : {false, true}) {
        std::vector<Point> line{{0, 0}};
        appendArcTo(line, {0, 0}, 50, 50, 0, false, sweep, {100, 0}, 1);
        EXPECT_FLOAT_EQ(line.back().x, 100);
        EXPECT_FLOAT_EQ(line.back().y, 0);
        float far = 0;
        for (const Point& p : line) {
            EXPECT_NEAR(std::hypot(p.x - 50, p.y), 50, 0.01);
            if (std::fabs(p.y) > std::fabs(far)) far = p.y;
        }
        EXPECT_NEAR(far, sweep ? -50 : 50, 0.5);
    }
    // To where it is: nothing. No radius: a line. Too small a one: grown until it reaches.
    std::vector<Point> line{{5, 5}};
    appendArcTo(line, {5, 5}, 10, 10, 0, true, true, {5, 5}, 1);
    EXPECT_EQ(line.size(), 1u);
    appendArcTo(line, {5, 5}, 0, 10, 0, true, true, {9, 5}, 1);
    ASSERT_EQ(line.size(), 2u);
    EXPECT_FLOAT_EQ(line[1].x, 9);
    line = {{0, 0}};
    appendArcTo(line, {0, 0}, 1, 1, 0, false, true, {20, 0}, 1);
    EXPECT_FLOAT_EQ(line.back().x, 20);
    for (const Point& p : line) EXPECT_NEAR(std::hypot(p.x - 10, p.y), 10, 0.01);
}

TEST(Raster, StrokesAreAsWideAsAskedAndCapped) {
    const std::vector<Point> line{{10, 10}, {30, 10}};
    const auto drawn = [&](uint8_t cap) {
        Canvas c(40, 20);
        c.fill(strokeOutline(line, false, StrokeStyle{4, cap, 0, 4}, 1), false, solid({0, 0, 0, 255}));
        return area(c);
    };
    EXPECT_NEAR(drawn(0), 80, 0.5);                    // butt
    EXPECT_NEAR(drawn(1), 80 + 3.14159 * 4, 0.7);      // round: a circle of radius 2 more
    EXPECT_NEAR(drawn(2), 96, 0.5);                    // square: 2 more at each end
}

TEST(Raster, MatricesUndoThemselves) {
    const Matrix m = Matrix::translate(7, -3).after(Matrix{0.6f, 0.8f, -0.8f, 0.6f, 0, 0}).after(Matrix::scaling(2, 3));
    const auto back = m.inverse();
    ASSERT_TRUE(back);
    const Point p = back->apply(m.apply({11, 13}));
    EXPECT_NEAR(p.x, 11, 1e-3);
    EXPECT_NEAR(p.y, 13, 1e-3);
    EXPECT_FALSE(Matrix::scaling(0, 1).inverse());
}

TEST(Raster, AGradientGoesFromOneColourToTheOther) {
    auto g = std::make_shared<GradientPaint>();
    g->x2 = 100;
    g->stops = {{0, {0, 0, 0, 255}}, {1, {200, 100, 0, 255}}};
    Canvas c(100, 1);
    c.fill({{{0, 0}, {100, 0}, {100, 1}, {0, 1}}}, false, Paint{{}, g, 1});
    const Raster r = c.toRaster();
    EXPECT_LE(at(r, 0, 0)[0], 2);
    EXPECT_NEAR(at(r, 50, 0)[0], 101, 2);
    EXPECT_NEAR(at(r, 50, 0)[1], 50, 2);
    EXPECT_GE(at(r, 99, 0)[0], 198);
}

// From red to a blue that can't be seen. In CSS's gradients it stays red as it fades; in
// SVG's and a canvas's it goes to blue meanwhile (the numbers are Chromium's).
TEST(Raster, AGradientFadesOutAsCssOrAsSvgDoes) {
    for (const bool apart : {false, true}) {
        auto g = std::make_shared<GradientPaint>();
        g->x2 = 100;
        g->apart = apart;
        g->stops = {{0, {255, 0, 0, 255}}, {1, {0, 0, 255, 0}}};
        const Color quarter = g->at({25.5f, 0}), later = g->at({75.5f, 0});
        EXPECT_NEAR(quarter.r, apart ? 189 : 255, 2);
        EXPECT_NEAR(quarter.b, apart ? 64 : 0, 2);
        EXPECT_NEAR(quarter.a, 190, 2);
        EXPECT_NEAR(later.r, apart ? 62 : 255, 2);
        EXPECT_NEAR(later.b, apart ? 193 : 0, 2);
        EXPECT_NEAR(later.a, 62, 2);
    }
}

TEST(Raster, LayersFadeBlendAndAreMasked) {
    Canvas under(4, 1), layer(4, 1);
    under.fillRect(0, 0, 4, 1, {200, 200, 200, 255});
    layer.fillRect(0, 0, 4, 1, {100, 0, 0, 255});
    Canvas faded = under;
    faded.composite(layer, 0.5f);
    EXPECT_NEAR(at(faded.toRaster(), 0, 0)[0], 150, 1);
    Canvas multiplied = under;
    multiplied.composite(layer, 1, nullptr, BlendMode::Multiply);
    EXPECT_NEAR(at(multiplied.toRaster(), 0, 0)[0], 78, 1);
    Canvas masked = under;
    const Canvas half = Canvas::coverage(4, 1, {{{0, 0}, {2, 0}, {2, 1}, {0, 1}}}, false);
    masked.composite(layer, 1, &half);
    const Raster r = masked.toRaster();
    EXPECT_EQ(at(r, 1, 0)[0], 100);
    EXPECT_EQ(at(r, 2, 0)[0], 200);
}

TEST(Raster, WhatIsntANumberIsLeftOut) {
    Canvas c(8, 8);
    const float nan = std::nanf(""), inf = INFINITY;
    c.fill({{{nan, 0}, {4, nan}, {inf, 8}}, {{-1e30f, 0}, {1e30f, 0}, {0, 1e30f}}}, false, solid({0, 0, 0, 255}));
    c.drawRaster(Raster{}, 0, 0, 8, 8);
    c.setClip(nan, nan, inf, inf);
    c.fillRect(nan, 0, 4, 4, {0, 0, 0, 255});
    for (const float v : c.pixels()) EXPECT_TRUE(std::isfinite(v));
}

// A canvas used again after clear(), and what's kept to where it was drawn on (compositing,
// masks): as with new ones, whatever was drawn before.
TEST(Raster, UsedAgainAsNew) {
    uint32_t seed = 7;
    const auto next = [&](int n) { seed = seed * 1664525u + 1013904223u; return static_cast<int>((seed >> 8) % static_cast<uint32_t>(n)); };
    const auto draw = [&](Canvas& c, uint32_t from) {
        seed = from;
        for (int i = 0; i < 3; ++i) {
            const Color color{static_cast<uint8_t>(next(256)), static_cast<uint8_t>(next(256)), static_cast<uint8_t>(next(256)), static_cast<uint8_t>(55 + next(200))};
            c.fillRect(static_cast<float>(next(90) - 20) + 0.3f, static_cast<float>(next(60) - 20) + 0.6f, static_cast<float>(1 + next(40)), static_cast<float>(1 + next(30)), color, static_cast<float>(next(6)));
        }
        if (next(4) == 0) c.gaussianBlur(1.5f, 1);
        if (next(4) == 0) c.offset(next(30) - 15, next(20) - 10);
        if (next(5) == 0) c.put(c.cropped({5, 6, 25, 30}), next(70) - 10, next(50) - 10);
    };
    Canvas layer(80, 50), mask(80, 50), through(80, 50);
    for (uint32_t k = 1; k <= 300; ++k) {
        layer.clear();
        mask.clear();
        through.clear();
        Canvas new_layer(80, 50), new_mask(80, 50), new_through(80, 50), a(80, 50), b(80, 50);
        draw(layer, k), draw(new_layer, k);
        draw(mask, k + 1000), draw(new_mask, k + 1000);
        draw(through, k + 2000), draw(new_through, k + 2000);
        mask.toMask(k % 2 == 0, k % 3 == 0 ? &through : nullptr);
        std::vector<float> want(80 * 50);
        for (size_t i = 0; i < want.size(); ++i) {
            const float* p = &new_mask.pixels()[i * 4];
            want[i] = k % 2 == 0 ? 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2] : p[3];
            if (k % 3 == 0) want[i] *= new_through.pixels()[i * 4 + 3];
        }
        const Canvas whole = Canvas::fromAlpha(80, 50, want);
        ASSERT_EQ(mask.pixels(), whole.pixels()) << k;
        draw(a, k + 3000), draw(b, k + 3000);
        const BlendMode blend = k % 5 == 0 ? BlendMode::Multiply : BlendMode::Normal;
        a.composite(layer, 0.8f, k % 4 ? &mask : nullptr, blend);
        b.composite(new_layer, 0.8f, k % 4 ? &whole : nullptr, blend);
        ASSERT_EQ(a.pixels(), b.pixels()) << k;
        const auto x = a.covered(), y = Canvas(a).covered();
        ASSERT_EQ(x.box, y.box);
        if (x.box[2] > x.box[0]) {
            Canvas back(80, 50);
            back.put(a.cropped(x.box), x.box[0], x.box[1]);
            ASSERT_EQ(back.pixels(), a.pixels()) << k;
        }
    }
}
