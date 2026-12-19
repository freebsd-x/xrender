#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <hb.h>

namespace fbx::xrender {

struct ShapedGlyph {
    uint32_t glyph_index_; // Glyph ID within the face that produced it
    uint32_t face_id_;     // face_id_ of the FontFace that owns this glyph
    float    x_advance_;   // Horizontal advance in reference pixels (kRefSize)
    float    y_advance_;   // Vertical advance (non-zero for vertical scripts)
    float    x_offset_;    // Horizontal kerning / positional offset
    float    y_offset_;    // Vertical   kerning / positional offset
    uint32_t cluster_;     // Byte offset into the source UTF-8 string
    // A colour icon's layer (icons/icons.txt, "~accent"): 0, the text's own colour; else
    // the colour of xkit's ThemeRole of that number, and kSoftRole the text's, fainter.
    // A colour icon comes as its layers, one after another at the same place: all but the
    // last advance nothing.
    uint8_t  role_{0};
    static constexpr uint8_t kSoftRole = 17;
};

// Text shaper wrapping a re-usable HarfBuzz buffer.
// Acquire the process-wide singleton via getInstance().
class TextShaper {
public:
    TextShaper() noexcept;
    ~TextShaper() noexcept;

    TextShaper(const TextShaper&)            = delete;
    TextShaper& operator=(const TextShaper&) = delete;

    // Shape utf8_text with primary_font (primary_face_id used in ShapedGlyph.face_id_).
    // If emoji_font is non-null, any glyph with index 0 from the primary face is
    // re-shaped against emoji_font and the resulting glyph records carry emoji_face_id.
    [[nodiscard]] std::vector<ShapedGlyph>
    shapeText(const std::string& utf8_text,
              hb_font_t*         primary_font,
              uint32_t           primary_face_id,
              hb_font_t*         emoji_font    = nullptr,
              uint32_t           emoji_face_id = 0,
              int                korean_first  = -1) noexcept;   // -1: when the text has Hangul

    // Process-wide singleton (created on first call).
    [[nodiscard]] static TextShaper& getInstance() noexcept;

    // Where the emoji are in a text, as byte ranges: each whole, with what makes one of
    // several characters (a family, a flag, a skin tone, a keycap).
    struct Range { size_t begin, end; };
    [[nodiscard]] static std::vector<Range> emojiIn(std::string_view utf8) noexcept;

private:
    std::vector<ShapedGlyph> shapePlain(const std::string& utf8_text, hb_font_t* primary_font, uint32_t primary_face_id,
                                        hb_font_t* emoji_font, uint32_t emoji_face_id, int korean_first) noexcept;
    void fillMissing(const std::string& utf8_text, hb_font_t* font, uint32_t face_id,
                     std::vector<ShapedGlyph>& result) noexcept;
    hb_buffer_t* hb_buffer_{nullptr};
    bool in_rtl_split_ = false;   // shaping the pieces of a right-to-left run (shapeRun)

    // Shape a text run with a specific font; fills result in-place.
    void shapeRun(const char* utf8, int len, int src_offset,
                  hb_font_t* font, uint32_t face_id,
                  std::vector<ShapedGlyph>& out) noexcept;
};

} // namespace fbx::xrender
