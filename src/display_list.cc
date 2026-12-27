#include <cstddef>
#include "xrender/display_list.h"
#include <algorithm>
#include <cstring>
#include <iostream>

namespace fbx::xrender {

std::expected<void, std::error_code> DisplayList::addCommand(fbx::shared::CommandType type, std::span<const uint8_t> data) noexcept {
    try {
        // Start every record on an 8-byte boundary: consumers read the
        // RectData/TextData/ImageData (which holds a pointer) in place, and a
        // record after a DrawText's variable-length string otherwise landed at
        // an odd offset — misaligned loads (UB; flagged by UBSan in every app).
        constexpr size_t kAlign = 8;
        uint32_t offset = static_cast<uint32_t>((data_buffer_.size() + kAlign - 1) & ~(kAlign - 1));

        if (!data.empty()) {
            data_buffer_.resize(offset + data.size());
            std::memcpy(data_buffer_.data() + offset, data.data(), data.size());
            // An image's record has padding (before its pointer, and at its end), which is
            // as the caller's stack had it unless they cleared it. Frames are compared byte
            // for byte: an image that hadn't changed was drawn again, and all around it
            // (a web page's pictures, many times a second). Cleared here, for every caller.
            if (type == fbx::shared::CommandType::DrawImage && data.size() == sizeof(fbx::shared::ImageData)) {
                using I = fbx::shared::ImageData;
                uint8_t* at = data_buffer_.data() + offset;
                constexpr size_t gap = offsetof(I, texture_id_) + sizeof(uint32_t), ptr = offsetof(I, pixel_ptr_);
                constexpr size_t end = offsetof(I, opacity_) + sizeof(float);
                std::memset(at + gap, 0, ptr - gap);
                std::memset(at + end, 0, sizeof(I) - end);
            }
        }
        
        commands_.push_back({type, offset, static_cast<uint32_t>(data.size())});
        return {};
    } catch (const std::bad_alloc&) {
        return std::unexpected(std::make_error_code(std::errc::not_enough_memory));
    } catch (...) {
        return std::unexpected(std::make_error_code(std::errc::io_error));
    }
}

std::span<const fbx::shared::DrawCommand> DisplayList::getCommands() const noexcept {
    return commands_;
}

std::span<const uint8_t> DisplayList::getDataBuffer() const noexcept {
    return data_buffer_;
}

void DisplayList::scaleAlphaFrom(size_t from_index, float factor) noexcept {
    for (size_t i = from_index; i < commands_.size(); ++i) {
        const auto& cmd = commands_[i];
        if (cmd.data_size_ == 0) continue;
        uint8_t* p = data_buffer_.data() + cmd.data_offset_;
        switch (cmd.type_) {
            case fbx::shared::CommandType::DrawRect: {
                auto* r = reinterpret_cast<fbx::shared::RectData*>(p);
                r->a_ *= factor;
                r->shadow_alpha_ *= factor;
                break;
            }
            case fbx::shared::CommandType::DrawText: {
                reinterpret_cast<fbx::shared::TextData*>(p)->a_ *= factor;
                break;
            }
            case fbx::shared::CommandType::DrawPath: {
                reinterpret_cast<fbx::shared::PathData*>(p)->a_ *= factor;
                break;
            }
            default: break;  // images / transforms / scissors carry no alpha to scale
        }
    }
}

void DisplayList::scaleGeometry(float s) noexcept {
    if (s == 1.0f || !(s > 0.0f)) return;
    using fbx::shared::CommandType;
    for (const auto& cmd : commands_) {
        if (cmd.data_size_ == 0) continue;
        uint8_t* p = data_buffer_.data() + cmd.data_offset_;
        switch (cmd.type_) {
            case CommandType::DrawRect: {
                auto* r = reinterpret_cast<fbx::shared::RectData*>(p);
                r->x_ *= s; r->y_ *= s; r->width_ *= s; r->height_ *= s;
                r->border_radius_ *= s; r->shadow_blur_ *= s;
                break;
            }
            case CommandType::DrawText: {
                auto* t = reinterpret_cast<fbx::shared::TextData*>(p);
                t->x_ *= s; t->y_ *= s; t->font_size_ *= s;
                break;
            }
            case CommandType::DrawImage: {
                auto* i = reinterpret_cast<fbx::shared::ImageData*>(p);
                i->x_ *= s; i->y_ *= s; i->width_ *= s; i->height_ *= s;
                break;
            }
            case CommandType::SetScissor: {
                auto* c = reinterpret_cast<fbx::shared::ScissorData*>(p);
                c->x_ *= s; c->y_ *= s; c->width_ *= s; c->height_ *= s;
                break;
            }
            case CommandType::DrawPath: {
                auto* d = reinterpret_cast<fbx::shared::PathData*>(p);
                d->x_ *= s; d->y_ *= s;
                if (cmd.data_size_ < sizeof(*d) + uint64_t{d->num_ops_} * sizeof(fbx::shared::PathOp)) break;
                auto* op = reinterpret_cast<fbx::shared::PathOp*>(d + 1);
                for (uint32_t k = 0; k < d->num_ops_; ++k)
                    for (float& v : op[k].points_) v *= s;
                break;
            }
            default: break;   // colours and resets: nothing to scale
        }
    }
}

void DisplayList::transformRectColors(size_t from, size_t to,
                                      void (*fn)(float& r, float& g, float& b, float a)) noexcept {
    to = std::min(to, commands_.size());
    for (size_t i = from; i < to; ++i) {
        const auto& cmd = commands_[i];
        if (cmd.type_ != fbx::shared::CommandType::DrawRect || cmd.data_size_ == 0) continue;
        auto* r = reinterpret_cast<fbx::shared::RectData*>(data_buffer_.data() + cmd.data_offset_);
        fn(r->r_, r->g_, r->b_, r->a_);
    }
}

void DisplayList::clear() noexcept {
    commands_.clear();
    data_buffer_.clear();
}

} // namespace fbx::xrender
