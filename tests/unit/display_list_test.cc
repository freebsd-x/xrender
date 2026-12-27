// DisplayList::scaleGeometry: a list laid out in logical pixels, drawn at a
// display's scale (HiDPI).

#include "xrender/display_list.h"
#include <gtest/gtest.h>
#include <cstring>
#include <vector>

namespace fbx::xrender {
namespace {

using fbx::shared::CommandType;

template <class T>
void add(DisplayList& dl, CommandType type, const T& data, std::span<const uint8_t> tail = {}) {
    std::vector<uint8_t> bytes(sizeof(T) + tail.size());
    std::memcpy(bytes.data(), &data, sizeof(T));
    if (!tail.empty()) std::memcpy(bytes.data() + sizeof(T), tail.data(), tail.size());
    ASSERT_TRUE(dl.addCommand(type, bytes).has_value());
}

template <class T>
T at(const DisplayList& dl, size_t i) {
    T t{};
    std::memcpy(&t, dl.getDataBuffer().data() + dl.getCommands()[i].data_offset_, sizeof(T));
    return t;
}

TEST(DisplayListTest, ScaleGeometryScalesPositionsSizesAndNotColours) {
    DisplayList dl;
    add(dl, CommandType::DrawRect, shared::RectData{10, 20, 30, 40, 0.1f, 0.2f, 0.3f, 0.4f, 6, 8, 0.5f});
    shared::TextData text{};
    text.x_ = 5; text.y_ = 7; text.font_size_ = 14; text.a_ = 1; text.string_length_ = 2;
    add(dl, CommandType::DrawText, text, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>("hi"), 2));
    shared::ImageData image{};
    image.x_ = 1; image.y_ = 2; image.width_ = 3; image.height_ = 4; image.pixel_width_ = 16;
    add(dl, CommandType::DrawImage, image);
    add(dl, CommandType::SetScissor, shared::ScissorData{2, 4, 100, 50});
    shared::PathData path{};
    path.x_ = 3; path.y_ = 3; path.num_ops_ = 1;
    shared::PathOp op{shared::PathOpType::LineTo, {1, 2, 3, 4, 5, 6}};
    add(dl, CommandType::DrawPath, path, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&op), sizeof(op)));

    dl.scaleGeometry(2.0f);

    const auto r = at<shared::RectData>(dl, 0);
    EXPECT_FLOAT_EQ(r.x_, 20); EXPECT_FLOAT_EQ(r.y_, 40); EXPECT_FLOAT_EQ(r.width_, 60); EXPECT_FLOAT_EQ(r.height_, 80);
    EXPECT_FLOAT_EQ(r.border_radius_, 12); EXPECT_FLOAT_EQ(r.shadow_blur_, 16);
    EXPECT_FLOAT_EQ(r.r_, 0.1f); EXPECT_FLOAT_EQ(r.a_, 0.4f); EXPECT_FLOAT_EQ(r.shadow_alpha_, 0.5f);
    const auto t = at<shared::TextData>(dl, 1);
    EXPECT_FLOAT_EQ(t.x_, 10); EXPECT_FLOAT_EQ(t.y_, 14); EXPECT_FLOAT_EQ(t.font_size_, 28);
    EXPECT_EQ(t.string_length_, 2u);
    const auto i = at<shared::ImageData>(dl, 2);
    EXPECT_FLOAT_EQ(i.width_, 6); EXPECT_FLOAT_EQ(i.height_, 8);
    EXPECT_EQ(i.pixel_width_, 16u);   // (the image's own pixels stay)
    const auto c = at<shared::ScissorData>(dl, 3);
    EXPECT_FLOAT_EQ(c.x_, 4); EXPECT_FLOAT_EQ(c.width_, 200);
    shared::PathOp scaled{};
    std::memcpy(&scaled, dl.getDataBuffer().data() + dl.getCommands()[4].data_offset_ + sizeof(shared::PathData), sizeof(scaled));
    EXPECT_FLOAT_EQ(scaled.points_[0], 2); EXPECT_FLOAT_EQ(scaled.points_[5], 12);
}

TEST(DisplayListTest, ScaleOneChangesNothing) {
    DisplayList dl;
    add(dl, CommandType::DrawRect, shared::RectData{10, 20, 30, 40, 0, 0, 0, 1, 6, 0, 0});
    dl.scaleGeometry(1.0f);
    dl.scaleGeometry(0.0f);   // (nonsense: ignored)
    EXPECT_FLOAT_EQ(at<shared::RectData>(dl, 0).width_, 30);
}

// The same image from two callers whose stacks differ: the same bytes in the list (frames
// are compared byte for byte; the padding used to tell them apart).
TEST(DisplayListTest, AnImageIsTheSameWhateverItsPaddingHeld) {
    static const uint8_t pixels[4] = {};
    const auto listWith = [](uint8_t stack) {
        alignas(shared::ImageData) uint8_t raw[sizeof(shared::ImageData)];
        std::memset(raw, stack, sizeof raw);
        auto* i = reinterpret_cast<shared::ImageData*>(raw);
        i->x_ = 1; i->y_ = 2; i->width_ = 3; i->height_ = 4;
        i->texture_id_ = 7; i->pixel_ptr_ = pixels; i->pixel_width_ = 1; i->pixel_height_ = 1;
        i->uv_x0_ = 0; i->uv_y0_ = 0; i->uv_x1_ = 1; i->uv_y1_ = 1; i->opacity_ = 0.5f;
        DisplayList dl;
        (void)dl.addCommand(CommandType::DrawImage, {raw, sizeof raw});
        return std::vector<uint8_t>(dl.getDataBuffer().begin(), dl.getDataBuffer().end());
    };
    const auto a = listWith(0x00), b = listWith(0xa5);
    EXPECT_EQ(a, b);
    shared::ImageData kept{};
    std::memcpy(&kept, b.data(), sizeof(kept));
    EXPECT_EQ(kept.texture_id_, 7u); EXPECT_EQ(kept.pixel_ptr_, pixels); EXPECT_FLOAT_EQ(kept.opacity_, 0.5f);
}

}  // namespace
}  // namespace fbx::xrender
