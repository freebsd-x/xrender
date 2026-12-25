#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>
#include <system_error>

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>

namespace fbx::xrender {

class GlyphCache;

// ── Font description types ────────────────────────────────────────────────────

// CSS-compatible weight values (100–900).
enum class FontWeight : uint16_t {
    Thin       = 100,
    ExtraLight = 200,
    Light      = 300,
    Regular    = 400,
    Medium     = 500,
    SemiBold   = 600,
    Bold       = 700,
    ExtraBold  = 800,
    Black      = 900,
};

enum class FontStyle : uint8_t {
    Normal  = 0,
    Italic  = 1,
    Oblique = 2,
};

// A loaded font face pairing FreeType and HarfBuzz.
// Owned and cached by FontManager.
struct FontFace {
    FT_Library ft_lib_{nullptr};
    FT_Face    ft_face_{nullptr};
    hb_font_t* hb_font_{nullptr};
    uint32_t   face_id_{0}; // Unique ID assigned by FontManager (never 0)
    std::shared_ptr<const std::string> memory_; // what a face opened from memory is reading

    FontFace() noexcept = default;
    ~FontFace() noexcept;

    FontFace(const FontFace&)            = delete;
    FontFace& operator=(const FontFace&) = delete;
    FontFace(FontFace&&) noexcept;
    FontFace& operator=(FontFace&&) noexcept;

    [[nodiscard]] bool valid() const noexcept { return ft_face_ != nullptr; }
};

// ── FontManager ───────────────────────────────────────────────────────────────

class FontManager {
public:
    static void init() noexcept;    // Call once at startup (initialises Fontconfig).
    static void cleanup() noexcept; // Call once at shutdown.

    // A directory of fonts opened before a sandbox (capability mode) shuts out paths:
    // a face whose file is under `dir` can still be loaded, through `fd` (openat). The
    // descriptor needs lookup and read rights; the manager keeps it.
    static void addFontRoot(const std::string& dir, int fd) noexcept;

    // The desktop's own fonts (NanumGothic, for Korean when the system has no
    // font with Hangul): $FBX_FONT_DIR, share/freebsdx/fonts beside the program,
    // a build's source tree, or /usr/local/share/freebsdx/fonts. Empty if none.
    [[nodiscard]] static const std::string& bundledFontDir() noexcept;

    // Look up (or load) a font face matching the given description.
    // An empty family string means "default UI font" (the system sans-serif).
    // Returns nullptr if the font cannot be found or loaded.
    [[nodiscard]] static FontFace* getFace(
        const std::string& family = "",
        FontWeight weight = FontWeight::Regular,
        FontStyle  style  = FontStyle::Normal
    ) noexcept;

    // A face from bytes in memory (woff, woff2, ttf, otf), found afterwards by getFace with
    // this family, weight and style. Null if it can't be opened. `variable_weight` is what
    // a variable font is set to. Nothing but FreeType looks at the bytes, which may be
    // anything: a web page's, say. `optical_size`: what its optical-size axis (opsz) is
    // set to, if it has one and this isn't 0.
    [[nodiscard]] static FontFace* addMemoryFace(const std::string& family,
                                                 FontWeight weight,
                                                 FontStyle style,
                                                 std::shared_ptr<const std::string> bytes,
                                                 FontWeight variable_weight,
                                                 float optical_size = 0) noexcept;

    // FreeBSD-X's own icons (shared/icons.h), built in; and whether text has any.
    // The icons come in four weights (icons/icon_font.cc): the one that goes with text of
    // `text`'s weight. An icon in bold text is bold.
    [[nodiscard]] static FontFace* getIconFace(FontWeight text = FontWeight::Regular) noexcept;
    // A colour icon's layers (the font's COLR table): each layer's glyph, and its colour
    // as a ShapedGlyph::role_. Empty for a glyph of one colour, or of another face.
    struct Layer { uint32_t glyph; uint8_t role; };
    [[nodiscard]] static const std::vector<Layer>& iconLayers(FontFace* face, uint32_t glyph) noexcept;
    // The weight a face was asked for in (Regular for one never seen).
    [[nodiscard]] static FontWeight weightOf(uint32_t face_id) noexcept;
    [[nodiscard]] static bool hasIcons(std::string_view utf8) noexcept;

    // Signs neither text nor emoji fonts have (Noto Sans Symbols 2), or nullptr.
    [[nodiscard]] static FontFace* getSymbolFace() noexcept;

    // Returns the emoji fallback face (Noto Color Emoji / similar), or nullptr.
    [[nodiscard]] static FontFace* getEmojiFace() noexcept;

    // Last-resort fallback (DejaVu Sans): arrows, ⏏, ✕ and other symbols that
    // neither the UI font (Noto Sans) nor the emoji/symbols face covers.
    // Returns nullptr if no such font is installed.
    [[nodiscard]] static FontFace* getLastResortFace() noexcept;
    // X Hangul for Korean and English chosen (Settings > Appearance) and found: the default
    // family's text is in it (getFace).
    [[nodiscard]] static bool textInXHangul() noexcept;
    // X Hangul Mono's family name for getFace and DrawText: a letter 500 of its em, a syllable
    // 1000; italic is it slanted. Not installed: the standard monospace, said once.
    static constexpr const char* kXHangulMono = "X Hangul Mono";
    // Its files are here: whether to offer it. Looked for once (before the sandbox, then).
    [[nodiscard]] static bool hasXHangulMono() noexcept;
    // Its file for a weight, or empty.
    [[nodiscard]] static std::string xHangulFileFor(FontWeight weight) noexcept;
    // Then, the standard face of that weight, kept for what X Hangul hasn't; else nullptr.
    [[nodiscard]] static FontFace* standardFace(FontWeight weight, bool italic) noexcept;
    // The same for a line whose face is `primary_face_id`: only if that is one of X Hangul's
    // own from getFace (the desktop's text), not another family's (serif, monospace).
    [[nodiscard]] static FontFace* standardFaceFor(uint32_t primary_face_id) noexcept;

    // Korean, Japanese and Chinese text the page's or UI's font lacks: the sans-serif
    // fontconfig gives for Korean (then Japanese, Chinese), or nullptr.
    // (`bold`: its family's, if it has one.)
    // (`italic`: slanted, unless it has an italic of its own.)
    [[nodiscard]] static FontFace* getCjkFace(bool bold = false, bool italic = false) noexcept;
    [[nodiscard]] static FontFace* getHangulFace(bool bold = false, bool italic = false) noexcept;   // Korean text's fallback, before getCjkFace's
    // Whether a face was asked for in a bold weight (600 and up): its fallbacks are bold too.
    [[nodiscard]] static bool isBold(uint32_t face_id) noexcept;
    // Whether a face was asked for in italic: its fallbacks are too.
    [[nodiscard]] static bool isItalic(uint32_t face_id) noexcept;
    [[nodiscard]] static bool hasHangul(std::string_view utf8) noexcept;

    // The fallback faces glyphs may come from, in order (emoji, CJK, last resort).
    [[nodiscard]] static FontFace* faceForId(uint32_t face_id, FontFace* primary) noexcept;

    // Pre-warm glyph cache: shape utf8_text with face and ensure every resulting
    // glyph is present in cache.  Call this before rendering each text string.
    static void ensureGlyphs(const std::string& utf8_text,
                              FontFace*          face,
                              GlyphCache&        cache) noexcept;

    // Measure the advance width of utf8_text at font_size pixels.
    [[nodiscard]] static float measureText(const std::string& utf8_text,
                                           float fontSize) noexcept;
    [[nodiscard]] static float measureText(const std::string& utf8_text,
                                           float              fontSize,
                                           const std::string& family,
                                           FontWeight         weight,
                                           FontStyle          style) noexcept;

    // Legacy compatibility: supply atlas+shaper pointers for measureText fallback.
    static void setTextProvider(const void* atlas, void* shaper) noexcept;

    // Resolve a font file path via Fontconfig.
    [[nodiscard]] static std::expected<std::string, std::error_code>
    findFontPath(const std::string& family,
                 bool bold   = false,
                 bool italic = false) noexcept;
};

} // namespace fbx::xrender
