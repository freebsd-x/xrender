#include "xrender/font_manager.h"
#include <sys/capsicum.h>
#include <algorithm>
#include "xrender/font_atlas.h"
#include "xrender/text_shaper.h"

#include <fontconfig/fontconfig.h>
#include <fontconfig/fcfreetype.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_COLOR_H
#include FT_TRUETYPE_TABLES_H
#include FT_MULTIPLE_MASTERS_H
#include <hb.h>
#include <hb-ft.h>
#include <hb-ot.h>

#include <shared/desktop_font.h>

#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#if defined(__FreeBSD__)
#include <sys/sysctl.h>
#endif

#include <atomic>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <vector>
#include <mutex>
#include <unordered_set>
#include <cstdlib>
#include <unordered_map>
#include <utility>

namespace fbx::xrender {

// ── FontFace lifecycle ────────────────────────────────────────────────────────

FontFace::~FontFace() noexcept {
    if (hb_font_) { hb_font_destroy(hb_font_); hb_font_ = nullptr; }
    if (ft_face_) { FT_Done_Face(ft_face_);    ft_face_ = nullptr; }
    if (ft_lib_)  { FT_Done_FreeType(ft_lib_); ft_lib_  = nullptr; }
}

FontFace::FontFace(FontFace&& o) noexcept
    : ft_lib_(std::exchange(o.ft_lib_, nullptr)),
      ft_face_(std::exchange(o.ft_face_, nullptr)),
      hb_font_(std::exchange(o.hb_font_, nullptr)),
      face_id_(std::exchange(o.face_id_, 0u)),
      memory_(std::move(o.memory_)) {}

FontFace& FontFace::operator=(FontFace&& o) noexcept {
    if (this != &o) {
        if (hb_font_) hb_font_destroy(hb_font_);
        if (ft_face_) FT_Done_Face(ft_face_);
        if (ft_lib_)  FT_Done_FreeType(ft_lib_);
        ft_lib_  = std::exchange(o.ft_lib_, nullptr);
        ft_face_ = std::exchange(o.ft_face_, nullptr);
        hb_font_ = std::exchange(o.hb_font_, nullptr);
        face_id_ = std::exchange(o.face_id_, 0u);
        memory_  = std::move(o.memory_);
    }
    return *this;
}

// ── Internal state ────────────────────────────────────────────────────────────

namespace {

struct FaceKey {
    std::string family;
    FontWeight  weight;
    FontStyle   style;
    bool operator==(const FaceKey&) const noexcept = default;
};

struct FaceKeyHash {
    std::size_t operator()(const FaceKey& k) const noexcept {
        std::size_t h = std::hash<std::string>{}(k.family);
        h ^= std::hash<uint16_t>{}(static_cast<uint16_t>(k.weight)) + 0x9e3779b9u + (h << 6) + (h >> 2);
        h ^= std::hash<uint8_t>{}(static_cast<uint8_t>(k.style))   + 0x9e3779b9u + (h << 6) + (h >> 2);
        return h;
    }
};

std::unordered_map<FaceKey, std::unique_ptr<FontFace>, FaceKeyHash> g_face_cache;
std::unordered_map<FaceKey, FontFace*, FaceKeyHash> g_face_substitutes;
// The standard faces beside X Hangul when it's the desktop's text (getFace, standardFace).
std::unordered_map<FaceKey, std::unique_ptr<FontFace>, FaceKeyHash> g_standard_faces;
// The faces getFace gave X Hangul's file in place of the standard one: only their text takes
// what's missing from the standard face (a page's serif or monospace text doesn't).
std::unordered_set<uint32_t> g_x_hangul_text_faces;
std::unique_ptr<FontFace> g_emoji_face;
bool g_emoji_tried = false;   // (none installed: not looked for again at every glyph)
std::unique_ptr<FontFace> g_last_resort_face;
bool g_last_resort_tried = false;
std::unique_ptr<FontFace> g_cjk_face, g_cjk_bold;
bool g_cjk_tried = false, g_cjk_bold_tried = false;
std::unique_ptr<FontFace> g_hangul_face, g_hangul_bold;
bool g_hangul_tried = false, g_hangul_bold_tried = false;
std::unordered_set<uint32_t> g_bold_faces;   // by id
std::unordered_map<uint32_t, FontWeight> g_face_weights;   // what each was asked for in, when not Regular
std::unordered_set<uint32_t> g_italic_faces;   // by id: asked for in italic (or oblique)
std::mutex g_bold_mutex;                     // theirs (faces are loaded with g_mutex held, or not)
std::mutex                g_mutex;
std::atomic<uint32_t>     g_next_face_id{1};
bool                      g_fc_ready{false};

// ── Internal helpers ──────────────────────────────────────────────────────────

// Map FontWeight → Fontconfig FC_WEIGHT constant (roughly).
int weightToFcWeight(FontWeight w) noexcept {
    switch (w) {
    case FontWeight::Thin:       return FC_WEIGHT_THIN;
    case FontWeight::ExtraLight: return FC_WEIGHT_EXTRALIGHT;
    case FontWeight::Light:      return FC_WEIGHT_LIGHT;
    case FontWeight::Regular:    return FC_WEIGHT_REGULAR;
    case FontWeight::Medium:     return FC_WEIGHT_MEDIUM;
    case FontWeight::SemiBold:   return FC_WEIGHT_DEMIBOLD;
    case FontWeight::Bold:       return FC_WEIGHT_BOLD;
    case FontWeight::ExtraBold:  return FC_WEIGHT_EXTRABOLD;
    case FontWeight::Black:      return FC_WEIGHT_BLACK;
    }
    return FC_WEIGHT_REGULAR;
}

std::string resolveViaFontconfig(const std::string& family,
                                  FontWeight         weight,
                                  FontStyle          style) noexcept {
    FcPattern* pat = FcPatternCreate();
    if (!pat) return {};

    if (!family.empty())
        FcPatternAddString(pat, FC_FAMILY,
                           reinterpret_cast<const FcChar8*>(family.c_str()));

    FcPatternAddInteger(pat, FC_WEIGHT, weightToFcWeight(weight));

    if (style == FontStyle::Italic)
        FcPatternAddInteger(pat, FC_SLANT, FC_SLANT_ITALIC);
    else if (style == FontStyle::Oblique)
        FcPatternAddInteger(pat, FC_SLANT, FC_SLANT_OBLIQUE);
    else
        FcPatternAddInteger(pat, FC_SLANT, FC_SLANT_ROMAN);

    FcConfigSubstitute(nullptr, pat, FcMatchPattern);
    FcDefaultSubstitute(pat);

    FcResult   result;
    FcPattern* match = FcFontMatch(nullptr, pat, &result);
    FcPatternDestroy(pat);
    if (!match) return {};

    FcChar8* file = nullptr;
    std::string path;
    if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch)
        path = reinterpret_cast<const char*>(file);
    FcPatternDestroy(match);
    return path;
}

// Try to set a variable font weight axis so we get intermediate weights
// (e.g. Medium=500) from a single variable font file; and its optical size, if asked.
void applyVariableWeight(FT_Library lib, FT_Face face,
                          hb_font_t* hbf, FontWeight weight, float optical_size = 0) noexcept {
    if (!FT_HAS_MULTIPLE_MASTERS(face)) return;

    FT_MM_Var* mm = nullptr;
    if (FT_Get_MM_Var(face, &mm)) return;

    std::vector<FT_Fixed> coords(mm->num_axis);
    FT_Get_Var_Design_Coordinates(face, mm->num_axis, coords.data());

    bool changed = false;
    for (FT_UInt i = 0; i < mm->num_axis; ++i) {
        if (mm->axis[i].tag == FT_MAKE_TAG('w','g','h','t')) {
            FT_Fixed req = static_cast<FT_Fixed>(static_cast<uint16_t>(weight)) << 16;
            // Clamp to axis range.
            req = std::max(mm->axis[i].minimum, std::min(mm->axis[i].maximum, req));
            coords[i] = req;
            changed = true;
        } else if (optical_size > 0 && mm->axis[i].tag == FT_MAKE_TAG('o','p','s','z')) {
            const auto req = static_cast<FT_Fixed>(optical_size * 65536.0f);
            coords[i] = std::max(mm->axis[i].minimum, std::min(mm->axis[i].maximum, req));
            changed = true;
        }
    }
    FT_Done_MM_Var(lib, mm);

    if (changed) {
        FT_Set_Var_Design_Coordinates(face, static_cast<FT_UInt>(coords.size()),
                                       coords.data());
        // Sync HarfBuzz to the new coordinates.
        hb_ft_font_changed(hbf);
    }
}

// Font directories opened before a sandbox, by path (with a trailing slash).
std::mutex g_roots_mutex;
std::vector<std::pair<std::string, int>> g_font_roots;

// A face's file through a directory opened earlier, for when a path can't be opened
// (a sandboxed app): its bytes, or nothing.
std::shared_ptr<const std::string> readUnderRoot(const std::string& path) noexcept {
    std::lock_guard lock(g_roots_mutex);
    for (const auto& [dir, fd] : g_font_roots) {
        if (path.compare(0, dir.size(), dir) != 0) continue;
        const std::string rest = path.substr(dir.size());
        if (rest.find("..") != std::string::npos) return nullptr;
        const int f = openat(fd, rest.c_str(), O_RDONLY | O_CLOEXEC);
        if (f < 0) continue;
        struct stat st {};
        auto bytes = std::make_shared<std::string>();
        if (fstat(f, &st) == 0 && st.st_size > 0 && st.st_size < (64 << 20)) {
            bytes->resize(static_cast<size_t>(st.st_size));
            size_t got = 0;
            while (got < bytes->size()) {
                const ssize_t n = read(f, bytes->data() + got, bytes->size() - got);
                if (n <= 0) break;
                got += static_cast<size_t>(n);
            }
            if (got != bytes->size()) bytes.reset();
        } else {
            bytes.reset();
        }
        close(f);
        return bytes;
    }
    return nullptr;
}

// From a file, or from memory if there are bytes.
std::unique_ptr<FontFace> loadFace(const std::string& path,
                                    FontWeight         weight,
                                    FontStyle          style,
                                    std::shared_ptr<const std::string> memory = nullptr,
                                    float optical_size = 0) noexcept {
    auto f = std::make_unique<FontFace>();
    f->face_id_ = g_next_face_id.fetch_add(1, std::memory_order_relaxed);
    if (weight >= FontWeight::SemiBold) {
        std::lock_guard lk(g_bold_mutex);
        g_bold_faces.insert(f->face_id_);
    }
    if (weight != FontWeight::Regular) {
        std::lock_guard lk(g_bold_mutex);
        g_face_weights[f->face_id_] = weight;
    }
    if (style != FontStyle::Normal) {
        std::lock_guard lk(g_bold_mutex);
        g_italic_faces.insert(f->face_id_);
    }

    if (FT_Init_FreeType(&f->ft_lib_)) {
        std::cerr << "[xrender] FontManager: FT_Init_FreeType failed\n";
        return nullptr;
    }
    if (memory) {
        f->memory_ = std::move(memory);
        if (FT_New_Memory_Face(f->ft_lib_, reinterpret_cast<const FT_Byte*>(f->memory_->data()),
                               static_cast<FT_Long>(f->memory_->size()), 0, &f->ft_face_)) {
            return nullptr;
        }
        // Bitmap-only and the like can't be drawn at any size.
        if (!FT_IS_SCALABLE(f->ft_face_)) return nullptr;
    } else if (u_int boxed = 0; (cap_getmode(&boxed) == 0 && boxed != 0) || FT_New_Face(f->ft_lib_, path.c_str(), 0, &f->ft_face_)) {
        // In a sandbox a path can't be opened (nor is it tried: the kernel would note a
        // refusal); a font directory opened before it can.
        f->ft_face_ = nullptr;
        if (auto bytes = readUnderRoot(path)) {
            f->memory_ = std::move(bytes);
            if (FT_New_Memory_Face(f->ft_lib_, reinterpret_cast<const FT_Byte*>(f->memory_->data()),
                                   static_cast<FT_Long>(f->memory_->size()), 0, &f->ft_face_))
                f->ft_face_ = nullptr;
        }
        if (!f->ft_face_) {
            std::cerr << "[xrender] FontManager: failed to load face: " << path << "\n";
            return nullptr;
        }
    }
    if (!FT_IS_SCALABLE(f->ft_face_)) {
        // Pictures of one size (Noto Color Emoji): its advances are the font's own, for the
        // size all text is laid out at; GlyphCache makes the pictures smaller.
        if (f->ft_face_->num_fixed_sizes == 0 || FT_Select_Size(f->ft_face_, 0) != 0) return nullptr;
        hb_face_t* hb = hb_ft_face_create_referenced(f->ft_face_);
        f->hb_font_ = hb_font_create(hb);
        hb_face_destroy(hb);
        hb_ot_font_set_funcs(f->hb_font_);
        const int scale = static_cast<int>(GlyphCache::kRefSize) * 64;
        hb_font_set_scale(f->hb_font_, scale, scale);
        return f;
    }
    FT_Set_Pixel_Sizes(f->ft_face_, 0, static_cast<FT_UInt>(GlyphCache::kRefSize));
    // Italic asked for and only an upright face to be had (most CJK fonts): slanted, as
    // browsers synthesize it, about 11 degrees. The face is this key's alone, so the
    // transform it keeps applies to its glyphs only; advances along x don't change.
    if (style != FontStyle::Normal && !(f->ft_face_->style_flags & FT_STYLE_FLAG_ITALIC)) {
        FT_Matrix shear{0x10000, 0x3333, 0, 0x10000};   // x += 0.2 y
        FT_Set_Transform(f->ft_face_, &shear, nullptr);
    }

    f->hb_font_ = hb_ft_font_create(f->ft_face_, nullptr);
    // Unhinted advances: text is drawn scaled from this reference size, and hinting would
    // round each advance to a whole pixel of it, an error every glyph at every size repeats.
    hb_ft_font_set_load_flags(f->hb_font_, FT_LOAD_NO_HINTING);

    applyVariableWeight(f->ft_lib_, f->ft_face_, f->hb_font_, weight, optical_size);

    return f;
}

} // anonymous namespace

// ── FontManager public API ────────────────────────────────────────────────────

void FontManager::init() noexcept {
    FcInit();
    g_fc_ready = true;
    std::cout << "[xrender] FontManager: Fontconfig ready.\n";
}

void FontManager::addFontRoot(const std::string& dir, int fd) noexcept {
    if (fd < 0 || dir.empty()) return;
    std::lock_guard lock(g_roots_mutex);
    g_font_roots.emplace_back(dir.back() == '/' ? dir : dir + '/', fd);
}

void FontManager::cleanup() noexcept {
    std::lock_guard lk(g_mutex);
    g_standard_faces.clear();
    g_x_hangul_text_faces.clear();
    g_face_cache.clear();
    g_emoji_face.reset();
    g_emoji_tried = false;
    g_last_resort_face.reset();
    g_last_resort_tried = false;
    g_cjk_face.reset();
    g_cjk_tried = false;
    g_hangul_face.reset();
    g_hangul_tried = false;
    g_cjk_bold.reset();
    g_cjk_bold_tried = false;
    g_hangul_bold.reset();
    g_hangul_bold_tried = false;
    g_bold_faces.clear();
    g_face_weights.clear();
    g_italic_faces.clear();
    FcFini();
}

static std::string xHangulMonoFile(FontWeight weight) noexcept;   // (below, with X Hangul's)

FontFace* FontManager::getFace(const std::string& family,
                                FontWeight         weight,
                                FontStyle          style) noexcept {
    FaceKey key{family, weight, style};

    {
        std::lock_guard lk(g_mutex);
        auto it = g_face_cache.find(key);
        if (it != g_face_cache.end()) return it->second.get();
        auto substitute = g_face_substitutes.find(key);
        if (substitute != g_face_substitutes.end()) return substitute->second;
    }

    // X Hangul Mono, by name: its own file, slanted for italic (loadFace: it has none, and the
    // standard italic's letters are wider than its cell); not there, the standard monospace's,
    // said once, not for each text.
    std::string path;
    if (family == kXHangulMono) {
        path = xHangulMonoFile(weight);
        if (path.empty()) {
            static std::once_flag said;
            std::call_once(said, [] {
                std::cerr << "[xrender] FontManager: X Hangul Mono was asked for, but its files aren't here:"
                             " the standard monospace font.\n";
            });
            return getFace("monospace", weight, style);
        }
    }
    if (path.empty()) path = resolveViaFontconfig(family, weight, style);
    if (path.empty()) {
        std::cerr << "[xrender] FontManager: no font for family='"
                  << family << "'\n";
        return nullptr;
    }
    // X Hangul for Korean and English (Settings > Appearance): the desktop's own text, the
    // default family, in it; the standard face kept beside it for what it hasn't (Greek,
    // Cyrillic, signs: TextShaper), opened now, while it still can be (before the sandbox).
    // Upright only: X Hangul has no italic, and italic text keeps the standard italic.
    bool in_x_hangul = false;
    if ((family.empty() || family == "sans-serif" || family == "sans") && style == FontStyle::Normal && textInXHangul()) {
        if (std::string x = xHangulFileFor(weight); !x.empty()) {
            auto standard = loadFace(path, weight, style);
            std::lock_guard lk(g_mutex);
            if (standard) g_standard_faces.emplace(key, std::move(standard));
            path = std::move(x);
            in_x_hangul = true;
        }
    }

    auto face = loadFace(path, weight, style);
    if (face && in_x_hangul) {
        std::lock_guard lk(g_mutex);
        g_x_hangul_text_faces.insert(static_cast<uint32_t>(face->face_id_));
    }
    if (!face) {
        // Usually the sandbox: a face not opened before it can't be opened at all. Keep
        // the text showing in something already loaded, and don't try this one again.
        FontFace* fallback = nullptr;
        if (!family.empty()) fallback = getFace({}, weight, style);
        if (!fallback && (weight != FontWeight::Regular || style != FontStyle::Normal)) fallback = getFace({}, FontWeight::Regular, FontStyle::Normal);
        std::lock_guard lk(g_mutex);
        g_face_substitutes[key] = fallback;
        return fallback;
    }

    std::lock_guard lk(g_mutex);
    auto [it, ok] = g_face_cache.emplace(key, std::move(face));
    return it->second.get();
}

FontFace* FontManager::addMemoryFace(const std::string& family,
                                      FontWeight weight,
                                      FontStyle style,
                                      std::shared_ptr<const std::string> bytes,
                                      FontWeight variable_weight,
                                      float optical_size) noexcept {
    if (!bytes || bytes->empty()) return nullptr;
    const FaceKey key{family, weight, style};
    {
        std::lock_guard lk(g_mutex);
        const auto it = g_face_cache.find(key);
        if (it != g_face_cache.end()) return it->second.get();
    }
    auto face = loadFace({}, variable_weight, style, std::move(bytes), optical_size);
    if (!face) return nullptr;
    std::lock_guard lk(g_mutex);
    auto [it, ok] = g_face_cache.emplace(key, std::move(face));
    return it->second.get();
}

// The icons (icons/icons.txt), built in: drawn the same whatever fonts there are.
// In four weights, each the same drawings with a line as heavy as its text's strokes
// (build_common/meson.build has the widths).
static constexpr unsigned char kIconFont[] = {
#include "icon_font.inc"
};
static constexpr unsigned char kIconFontLight[] = {
#include "icon_font_light.inc"
};
static constexpr unsigned char kIconFontSemibold[] = {
#include "icon_font_semibold.inc"
};
static constexpr unsigned char kIconFontBold[] = {
#include "icon_font_bold.inc"
};

FontFace* FontManager::getIconFace(FontWeight text) noexcept {
    const auto make = [](const unsigned char* data, size_t size, FontWeight as) {
        const auto bytes = std::make_shared<const std::string>(reinterpret_cast<const char*>(data), size);
        return addMemoryFace("FreeBSD-X Icons", as, FontStyle::Normal, bytes, as);
    };
    const auto w = static_cast<uint16_t>(text);
    if (w <= 300) {
        static FontFace* light = make(kIconFontLight, sizeof(kIconFontLight), FontWeight::Light);
        return light;
    }
    if (w >= 700) {
        static FontFace* bold = make(kIconFontBold, sizeof(kIconFontBold), FontWeight::Bold);
        return bold;
    }
    if (w >= 600) {
        static FontFace* semibold = make(kIconFontSemibold, sizeof(kIconFontSemibold), FontWeight::SemiBold);
        return semibold;
    }
    static FontFace* regular = make(kIconFont, sizeof(kIconFont), FontWeight::Regular);
    return regular;
}

const std::vector<FontManager::Layer>& FontManager::iconLayers(FontFace* face, uint32_t glyph) noexcept {
    static const std::vector<Layer> kNone;
    if (!face || !face->ft_face_) return kNone;
    static std::mutex mu;
    static std::map<std::pair<uint32_t, uint32_t>, std::vector<Layer>> known;
    std::lock_guard lk(mu);
    const auto key = std::make_pair(face->face_id_, glyph);
    if (const auto it = known.find(key); it != known.end()) return it->second;
    std::vector<Layer> layers;
    FT_LayerIterator it{};
    FT_UInt layer_glyph = 0, colour = 0;
    while (FT_Get_Color_Glyph_Layer(face->ft_face_, glyph, &layer_glyph, &colour, &it))
        layers.push_back({layer_glyph, colour == 0xFFFF || colour > 255 ? uint8_t{0} : static_cast<uint8_t>(colour)});
    return known.emplace(key, std::move(layers)).first->second;
}

FontWeight FontManager::weightOf(uint32_t face_id) noexcept {
    std::lock_guard lk(g_bold_mutex);
    const auto it = g_face_weights.find(face_id);
    return it == g_face_weights.end() ? FontWeight::Regular : it->second;
}

bool FontManager::hasIcons(std::string_view utf8) noexcept { return utf8.find("\xF4\x8F") != utf8.npos; }

FontFace* FontManager::getSymbolFace() noexcept {
    static FontFace* face = []() -> FontFace* {
        for (const char* family : {"Noto Sans Symbols 2", "Noto Sans Symbols"}) {
            const std::string path = resolveViaFontconfig(family, FontWeight::Regular, FontStyle::Normal);
            auto f = path.empty() ? nullptr : loadFace(path, FontWeight::Regular, FontStyle::Normal);
            // (Fontconfig has something else for a family that isn't there.)
            if (f && f->ft_face_ && FT_Get_Char_Index(f->ft_face_, 0x1F5B4) != 0) return f.release();
        }
        return nullptr;
    }();
    return face;
}

FontFace* FontManager::getEmojiFace() noexcept {
    {
        std::lock_guard lk(g_mutex);
        if (g_emoji_tried) return g_emoji_face.get();
    }

    // Try common emoji font families in priority order. The color-emoji fonts
    // come first; the monochrome Noto Sans Symbols fonts are the fallback that is
    // actually installed here and whose glyphs work with the SDF atlas.
    static const char* kEmojiFamilies[] = {
        "Noto Color Emoji", "Apple Color Emoji", "Segoe UI Emoji",
        "Twemoji", "Noto Emoji",
        "Noto Sans Symbols 2", "Noto Sans Symbols", nullptr
    };

    for (int i = 0; kEmojiFamilies[i]; ++i) {
        std::string path = resolveViaFontconfig(
            kEmojiFamilies[i], FontWeight::Regular, FontStyle::Normal);
        if (path.empty()) continue;

        auto face = loadFace(path, FontWeight::Regular, FontStyle::Normal);
        if (!face) continue;

        // Fontconfig substitutes a non-emoji font (e.g. Noto Sans) when the
        // requested family is absent, so a non-empty path does not mean the face
        // covers emoji. Require a representative glyph (U+1F50A 🔊) before
        // accepting it, otherwise keep looking down the list.
        if (face->ft_face_ && FT_Get_Char_Index(face->ft_face_, 0x1F50A) == 0)
            continue;

        std::lock_guard lk(g_mutex);
        if (g_emoji_tried) return g_emoji_face.get();   // (another thread was first)
        g_emoji_tried = true;
        g_emoji_face = std::move(face);
        std::cout << "[xrender] FontManager: emoji font loaded: " << path << "\n";
        return g_emoji_face.get();
    }

    std::lock_guard lk(g_mutex);
    if (!g_emoji_tried) std::cerr << "[xrender] FontManager: no emoji font found on system.\n";
    g_emoji_tried = true;
    return g_emoji_face.get();
}

FontFace* FontManager::getLastResortFace() noexcept {
    {
        std::lock_guard lk(g_mutex);
        if (g_last_resort_tried) return g_last_resort_face.get();
    }
    std::unique_ptr<FontFace> found;
    for (const char* family : {"DejaVu Sans", "DejaVu Sans Mono"}) {
        std::string path = resolveViaFontconfig(family, FontWeight::Regular, FontStyle::Normal);
        if (path.empty()) continue;
        auto face = loadFace(path, FontWeight::Regular, FontStyle::Normal);
        // Fontconfig substitutes when a family is absent: require an arrow (←).
        if (face && face->ft_face_ && FT_Get_Char_Index(face->ft_face_, 0x2190) != 0) {
            found = std::move(face);
            break;
        }
    }
    std::lock_guard lk(g_mutex);
    if (!g_last_resort_tried) {
        g_last_resort_tried = true;
        g_last_resort_face = std::move(found);
    }
    return g_last_resort_face.get();
}

// The sans-serif fontconfig picks for a language: the file, if any.
static std::string sansForLanguage(const char* lang) noexcept {
    FcPattern* pat = FcPatternCreate();
    if (!pat) return {};
    FcPatternAddString(pat, FC_FAMILY, reinterpret_cast<const FcChar8*>("sans-serif"));
    FcPatternAddString(pat, FC_LANG, reinterpret_cast<const FcChar8*>(lang));
    FcConfigSubstitute(nullptr, pat, FcMatchPattern);
    FcDefaultSubstitute(pat);
    FcResult result;
    FcPattern* match = FcFontMatch(nullptr, pat, &result);
    FcPatternDestroy(pat);
    if (!match) return {};
    FcChar8* file = nullptr;
    std::string path;
    if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch) path = reinterpret_cast<const char*>(file);
    FcPatternDestroy(match);
    return path;
}

// The bold of a font file's family: the face named Bold, else the file nearest a weight of
// 700 by its own account. (Nanum's Bold says it weighs 600 and its ExtraBold 700, and
// tells fontconfig it's Bold too; Chrome falls back to the Bold, so Korean text in bold
// came out heavier here: Clien's titles.)
static std::string boldOf(const std::string& regular) noexcept {
    int count = 0;
    FcPattern* self = FcFreeTypeQuery(reinterpret_cast<const FcChar8*>(regular.c_str()), 0, nullptr, &count);
    if (!self) return {};
    FcChar8* family = nullptr;
    std::string best, named;
    int best_off = 151;   // (no lighter than 550, no heavier than 850)
    FT_Library lib = nullptr;
    if (FcPatternGetString(self, FC_FAMILY, 0, &family) == FcResultMatch && FT_Init_FreeType(&lib) == 0) {
        FcPattern* want = FcPatternCreate();
        FcPatternAddString(want, FC_FAMILY, family);
        FcObjectSet* what = FcObjectSetBuild(FC_FILE, FC_SLANT, nullptr);
        if (FcFontSet* set = FcFontList(nullptr, want, what)) {
            for (int i = 0; i < set->nfont; ++i) {
                FcChar8* file = nullptr;
                int slant = 0;
                if (FcPatternGetString(set->fonts[i], FC_FILE, 0, &file) != FcResultMatch) continue;
                if (FcPatternGetInteger(set->fonts[i], FC_SLANT, 0, &slant) == FcResultMatch && slant != FC_SLANT_ROMAN) continue;
                FT_Face face = nullptr;
                if (FT_New_Face(lib, reinterpret_cast<const char*>(file), 0, &face) != 0) continue;
                if (named.empty() && face->style_name && std::string_view(face->style_name) == "Bold") named = reinterpret_cast<const char*>(file);
                if (const auto* os2 = static_cast<const TT_OS2*>(FT_Get_Sfnt_Table(face, FT_SFNT_OS2))) {
                    const int off = std::abs(static_cast<int>(os2->usWeightClass) - 700);
                    if (off < best_off) {
                        best_off = off;
                        best = reinterpret_cast<const char*>(file);
                    }
                }
                FT_Done_Face(face);
            }
            FcFontSetDestroy(set);
        }
        FcObjectSetDestroy(what);
        FcPatternDestroy(want);
    }
    if (lib) FT_Done_FreeType(lib);
    FcPatternDestroy(self);
    return named.empty() ? best : named;
}

bool FontManager::isBold(uint32_t face_id) noexcept {
    std::lock_guard lk(g_bold_mutex);
    return g_bold_faces.count(face_id) != 0;
}

// boldOf, remembered: it reads font files by path, which the sandbox shuts out, and the
// fallbacks' bolds are found before it (XApplication); their italics may be wanted after.
// The desktop's font as chosen (shared/desktop_font.h), read once.
static shared::desktopfont::Font chosenFont() noexcept {
    static const shared::desktopfont::Font f = [] {
        try { return shared::desktopfont::read(); } catch (...) { return shared::desktopfont::Font::Standard; }
    }();
    return f;
}
static const std::string& xHangulPath() noexcept;
static std::string boldPathOf(const std::string& regular) noexcept {
    // (X Hangul isn't fontconfig's: its bold is the file beside it)
    if (const std::string& x = xHangulPath(); !x.empty() && regular == x) {
        const std::string bold = x.substr(0, x.size() - std::string("Regular.ttf").size()) + "Bold.ttf";
        return ::access(bold.c_str(), R_OK) == 0 ? bold : std::string();
    }
    static std::mutex mu;
    static std::map<std::string, std::string> known;
    {
        std::lock_guard lk(mu);
        if (const auto it = known.find(regular); it != known.end()) return it->second;
    }
    std::string bold = boldOf(regular);
    std::lock_guard lk(mu);
    return known.emplace(regular, std::move(bold)).first->second;
}

bool FontManager::isItalic(uint32_t face_id) noexcept {
    std::lock_guard lk(g_bold_mutex);
    return g_italic_faces.count(face_id) != 0;
}

// A fallback's italic: the face at `path` (its bold's, if `bold` and there is one) asked
// for in italic, which slants it (loadFace) when it has no italic of its own. Made once
// each, when italic text first needs it; nullptr if it can't be had.
static std::map<std::string, std::unique_ptr<FontFace>> g_slanted;
static FontFace* slantedFace(std::string path, bool bold, FT_ULong has) noexcept {
    if (path.empty()) return nullptr;
    const std::string key = path + (bold ? "\x01b" : "");
    {
        std::lock_guard lk(g_mutex);
        if (const auto it = g_slanted.find(key); it != g_slanted.end()) return it->second.get();
    }
    std::unique_ptr<FontFace> found;
    if (bold) {
        if (std::string b = boldPathOf(path); !b.empty()) path = std::move(b);
    }
    auto face = loadFace(path, bold ? FontWeight::Bold : FontWeight::Regular, FontStyle::Italic);
    if (face && face->ft_face_ && FT_Get_Char_Index(face->ft_face_, has) != 0) found = std::move(face);
    std::lock_guard lk(g_mutex);
    auto [it, ok] = g_slanted.emplace(key, std::move(found));
    return it->second.get();
}

// The bold of the face `regular` opened, kept in `slot`.
static FontFace* boldFace(const std::string& regular, FT_ULong has, std::unique_ptr<FontFace>& slot, bool& tried) noexcept {
    {
        std::lock_guard lk(g_mutex);
        if (tried) return slot.get();
    }
    std::unique_ptr<FontFace> found;
    if (const std::string path = regular.empty() ? std::string() : boldPathOf(regular); !path.empty()) {
        auto face = loadFace(path, FontWeight::Bold, FontStyle::Normal);
        if (face && face->ft_face_ && FT_Get_Char_Index(face->ft_face_, has) != 0) found = std::move(face);
    }
    std::lock_guard lk(g_mutex);
    if (!tried) {
        tried = true;
        slot = std::move(found);
    }
    return slot.get();
}
static std::string g_cjk_path;   // (what getCjkFace opened)

// The running program's directory, or empty.
static std::string programDirectory() noexcept {
    char buf[PATH_MAX];
#if defined(__FreeBSD__)
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
    size_t len = sizeof(buf);
    if (::sysctl(mib, 4, buf, &len, nullptr, 0) != 0 || len == 0) return {};
    std::string p(buf);
#else
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return {};
    std::string p(buf, static_cast<size_t>(n));
#endif
    const auto slash = p.find_last_of('/');
    return slash == std::string::npos ? std::string() : p.substr(0, slash);
}

const std::string& FontManager::bundledFontDir() noexcept {
    static const std::string dir = [] {
        std::vector<std::string> dirs;
        if (const char* own = std::getenv("FBX_FONT_DIR"); own && *own) dirs.emplace_back(own);
        if (const std::string exe = programDirectory(); !exe.empty())
            for (const char* d : {"/../share/freebsdx/fonts", "/../sdk/xrender/fonts", "/../../sdk/xrender/fonts"})
                dirs.push_back(exe + d);
        dirs.emplace_back("/usr/local/share/freebsdx/fonts");
        for (const std::string& d : dirs)
            if (::access((d + "/NanumGothic.ttf").c_str(), R_OK) == 0) return d;
        return std::string();
    }();
    return dir;
}

// Whether the font file at `path` has the letter `c`, by fontconfig's account.
static bool fileHas(const std::string& path, FcChar32 c) noexcept {
    int count = 0;
    FcPattern* self = FcFreeTypeQuery(reinterpret_cast<const FcChar8*>(path.c_str()), 0, nullptr, &count);
    if (!self) return false;
    FcCharSet* set = nullptr;
    const bool has = FcPatternGetCharSet(self, FC_CHARSET, 0, &set) == FcResultMatch && FcCharSetHasChar(set, c);
    FcPatternDestroy(self);
    return has;
}

// Where X Hangul's files may be: FBX_XHANGUL_DIR alone if set (the tests); else beside the
// program's share, a build folder's, and the installed place.
static std::vector<std::string> xHangulDirs() {
    std::vector<std::string> dirs;
    if (const char* own = std::getenv("FBX_XHANGUL_DIR"); own && *own) dirs.emplace_back(own);
    else {
        if (const std::string exe = programDirectory(); !exe.empty()) {
            dirs.push_back(exe + "/../share/freebsdx/x-hangul");
            // The build folder's (sdk/xrender's, where hangul_font makes them), only when
            // the program runs from one: meson-private beside its top. Installed, never: a
            // folder above a program may be anyone's.
            std::string up = exe;
            for (int i = 0; i < 4; ++i, up += "/..")
                if (::access((up + "/meson-private").c_str(), F_OK) == 0) {
                    dirs.push_back(up + "/sdk/xrender");
                    break;
                }
        }
        dirs.emplace_back("/usr/local/share/freebsdx/x-hangul");
    }
    return dirs;
}

// X Hangul, our own Korean font (sdk/xrender/hangul), when the person chose it (Settings >
// Appearance; shared/desktop_font.h): its Regular, or empty. Read once, at the first face (the
// apps' preload, before their sandbox). In the style chosen (Round, Serif), or plain if that
// one's files aren't there (said in the log). Looked for in share/freebsdx/x-hangul (its own folder:
// not the fonts' one, which fontconfig is given, so it's never picked unchosen) and, run
// from a build folder, where the hangul_font tool makes them; $FBX_XHANGUL_DIR alone if set
// (the tests).
// Chosen and not found: the standard, said once in the log.
static const std::string& xHangulPath() noexcept {
    static const std::string path = []() -> std::string {
        try {
            if (chosenFont() == shared::desktopfont::Font::Standard) return {};
            const std::vector<std::string> dirs = xHangulDirs();
            const auto style = shared::desktopfont::readStyle();
            std::vector<std::string> names = {"XHangul"};
            if (style == shared::desktopfont::Style::Round) names.insert(names.begin(), "XHangulRound");
            if (style == shared::desktopfont::Style::Serif) names.insert(names.begin(), "XHangulSerif");
            for (const std::string& name : names) {
                for (const std::string& d : dirs) {
                    const std::string p = d + "/" + name + "-Regular.ttf";
                    if (::access(p.c_str(), R_OK) == 0 && fileHas(p, 0xAC00)) {
                        std::cout << "[xrender] FontManager: "
                                  << (chosenFont() == shared::desktopfont::Font::XHangulAll ? "Korean and English" : "Korean")
                                  << " text in X Hangul (" << p << ").\n";
                        return p;
                    }
                }
                if (names.size() > 1 && name == names.front())
                    std::cerr << "[xrender] FontManager: X Hangul's " << shared::desktopfont::styleWord(style)
                              << " style was chosen, but its files aren't here: the plain one.\n";
            }
            std::cerr << "[xrender] FontManager: X Hangul was chosen, but its files aren't here:"
                         " Korean text in the standard font.\n";
        } catch (...) {
        }
        return {};
    }();
    return path;
}

// X Hangul Mono (hangul/README.md), a family an app asks for by name (Terminal): its file for a
// weight, the Bold from SemiBold up, wherever X Hangul's files are; whatever the desktop's font
// is. Empty if it isn't there.
static std::string xHangulMonoFile(FontWeight weight) noexcept {
    try {
        static const std::string dir = []() -> std::string {
            for (const std::string& d : xHangulDirs())
                if (::access((d + "/XHangulMono-Regular.ttf").c_str(), R_OK) == 0) return d;
            return {};
        }();
        if (dir.empty()) return {};
        const std::string bold = dir + "/XHangulMono-Bold.ttf";
        if (weight >= FontWeight::SemiBold && ::access(bold.c_str(), R_OK) == 0) return bold;
        return dir + "/XHangulMono-Regular.ttf";
    } catch (...) {
        return {};
    }
}

bool FontManager::hasXHangulMono() noexcept { return !xHangulMonoFile(FontWeight::Regular).empty(); }

bool FontManager::textInXHangul() noexcept {
    return chosenFont() == shared::desktopfont::Font::XHangulAll && !xHangulPath().empty();
}

// X Hangul's file for a weight: its Light, Regular or Bold (SemiBold and up: the Bold, as
// the Korean faces have it); the Regular if that one's missing. Round and Serif have no Light
// (only big numerals use it): the plain one's, beside them.
std::string FontManager::xHangulFileFor(FontWeight weight) noexcept {
    const std::string& regular = xHangulPath();
    if (regular.empty()) return {};
    const char* name = weight <= FontWeight::Light ? "Light" : weight >= FontWeight::SemiBold ? "Bold" : "Regular";
    const std::string p = regular.substr(0, regular.size() - std::string("Regular.ttf").size()) + name + ".ttf";
    if (::access(p.c_str(), R_OK) == 0) return p;
    if (weight <= FontWeight::Light) {
        const std::string plain = regular.substr(0, regular.find_last_of('/') + 1) + "XHangul-Light.ttf";
        if (::access(plain.c_str(), R_OK) == 0) return plain;
    }
    return regular;
}

FontFace* FontManager::standardFace(FontWeight weight, bool italic) noexcept {
    std::lock_guard lk(g_mutex);
    for (const auto& [key, f] : g_standard_faces)
        if (key.weight == weight && (key.style == FontStyle::Italic) == italic && f) return f.get();
    for (const auto& [key, f] : g_standard_faces)   // (another weight: better than none)
        if ((key.style == FontStyle::Italic) == italic && f) return f.get();
    return nullptr;
}

FontFace* FontManager::standardFaceFor(uint32_t primary_face_id) noexcept {
    {
        std::lock_guard lk(g_mutex);
        if (!g_x_hangul_text_faces.contains(primary_face_id)) return nullptr;
    }
    return standardFace(weightOf(primary_face_id), isItalic(primary_face_id));
}

// The Korean sans: X Hangul if chosen (above), else the system's (fontconfig's pick for "ko"), else the desktop's own
// NanumGothic, made known to fontconfig only then (so its bold is found the same way).
// With neither, Hangul would draw as nothing: said once in the log.
static const std::string& koreanSans() noexcept {
    static const std::string path = [] {
        if (const std::string& x = xHangulPath(); !x.empty()) return x;
        if (std::string p = sansForLanguage("ko"); !p.empty() && fileHas(p, 0xAC00)) return p;
        if (const std::string& own = FontManager::bundledFontDir();
            !own.empty() && FcConfigAppFontAddDir(nullptr, reinterpret_cast<const FcChar8*>(own.c_str()))) {
            if (std::string p = sansForLanguage("ko"); !p.empty() && fileHas(p, 0xAC00)) {
                std::cout << "[xrender] FontManager: no Korean font installed: using the desktop's own (" << p << ").\n";
                return p;
            }
        }
        std::cerr << "[xrender] FontManager: no font has Hangul: Korean text will not show"
                     " (install ko-nanum-gothic, or the desktop's share/freebsdx/fonts).\n";
        return std::string();
    }();
    return path;
}

FontFace* FontManager::getCjkFace(bool bold, bool italic) noexcept {
    if (italic) {
        FontFace* upright = getCjkFace(bold);
        std::string path;
        {
            std::lock_guard lk(g_mutex);
            path = g_cjk_path;
        }
        FontFace* face = slantedFace(path, bold, 0x4E2D);
        return face ? face : upright;
    }
    if (bold) {
        FontFace* regular = getCjkFace();
        std::string path;
        {
            std::lock_guard lk(g_mutex);
            path = g_cjk_path;
        }
        FontFace* face = boldFace(path, 0x4E2D, g_cjk_bold, g_cjk_bold_tried);
        return face ? face : regular;
    }
    {
        std::lock_guard lk(g_mutex);
        if (g_cjk_tried) return g_cjk_face.get();
    }
    // One face for Korean, Japanese and Chinese text alike: the first that has Hangul,
    // kana and both Japan's and China's ideographs (Noto Sans CJK), else the first with Hangul or
    // ideographs (Nanum: Korean, but Japanese kana would be missing).
    (void)koreanSans();   // (with no Korean font installed, makes the desktop's own known first)
    std::unique_ptr<FontFace> found, partial;
    std::string found_path, partial_path;
    for (const char* lang : {"ko", "ja", "zh-cn", "zh-tw"}) {
        const std::string path = sansForLanguage(lang);
        if (path.empty()) continue;
        auto face = loadFace(path, FontWeight::Regular, FontStyle::Normal);
        if (!face || !face->ft_face_) continue;
        const auto has = [&](FT_ULong c) { return FT_Get_Char_Index(face->ft_face_, c) != 0; };
        // (Korean fonts have kana too, from KS X 1001, but not Japan's own simplified
        // kanji: 検 画 図; nor China's: 们 这.)
        const bool hangul = has(0xAC00), han = has(0x4E2D),
                   kana = has(0x3042) && has(0x691C) && has(0x753B) && has(0x56F3) && has(0x4EEC) && has(0x8FD9);
        if (hangul && kana && han) {
            found = std::move(face);
            found_path = path;
            break;
        }
        if (!partial && (hangul || han)) {
            partial = std::move(face);
            partial_path = path;
        }
    }
    if (!found) {
        found = std::move(partial);
        found_path = partial_path;
    }
    std::lock_guard lk(g_mutex);
    if (!g_cjk_tried) {
        g_cjk_tried = true;
        g_cjk_face = std::move(found);
        g_cjk_path = found_path;
    }
    return g_cjk_face.get();
}

// Korean text's own fallback: the Korean sans (Nanum here, koreanSans), for Hangul and
// the Hanja beside it; Japanese and Chinese text keeps getCjkFace's.
FontFace* FontManager::getHangulFace(bool bold, bool italic) noexcept {
    if (italic) {
        FontFace* upright = getHangulFace(bold);
        FontFace* face = upright ? slantedFace(koreanSans(), bold, 0xAC00) : nullptr;
        return face ? face : upright;
    }
    if (bold) {
        FontFace* face = boldFace(koreanSans(), 0xAC00, g_hangul_bold, g_hangul_bold_tried);
        return face ? face : getHangulFace();
    }
    {
        std::lock_guard lk(g_mutex);
        if (g_hangul_tried) return g_hangul_face.get();
    }
    std::unique_ptr<FontFace> found;
    if (const std::string& path = koreanSans(); !path.empty()) {
        auto face = loadFace(path, FontWeight::Regular, FontStyle::Normal);
        if (face && face->ft_face_ && FT_Get_Char_Index(face->ft_face_, 0xAC00) != 0) found = std::move(face);
    }
    std::lock_guard lk(g_mutex);
    if (!g_hangul_tried) {
        g_hangul_tried = true;
        g_hangul_face = std::move(found);
    }
    return g_hangul_face.get();
}

FontFace* FontManager::faceForId(uint32_t face_id, FontFace* primary) noexcept {
    for (const FontWeight w : {FontWeight::Regular, FontWeight::Bold, FontWeight::SemiBold, FontWeight::Light})
        if (FontFace* i = getIconFace(w); i && i->face_id_ == face_id) return i;
    if (FontFace* e = getEmojiFace(); e && e->face_id_ == face_id) return e;
    if (FontFace* s = getSymbolFace(); s && s->face_id_ == face_id) return s;
    if (FontFace* c = getCjkFace(); c && c->face_id_ == face_id) return c;
    if (FontFace* k = getHangulFace(); k && k->face_id_ == face_id) return k;
    {
        std::lock_guard lk(g_mutex);   // (those made: not made to be compared with)
        for (FontFace* b : {g_hangul_bold.get(), g_cjk_bold.get()})
            if (b && b->face_id_ == face_id) return b;
        for (const auto& [key, f] : g_slanted)
            if (f && f->face_id_ == face_id) return f.get();
        for (const auto& [key, f] : g_standard_faces)
            if (f && f->face_id_ == face_id) return f.get();
    }
    if (FontFace* l = getLastResortFace(); l && l->face_id_ == face_id) return l;
    return primary;
}

void FontManager::ensureGlyphs(const std::string& utf8_text,
                                FontFace*          face,
                                GlyphCache&        cache) noexcept {
    if (!face || utf8_text.empty()) return;

    // Shape with the primary face AND the emoji fallback so codepoints the
    // primary face lacks (🔊 ⌨ 🔋 …) are re-shaped against the emoji face and
    // their glyphs get added to the atlas under the emoji face id.
    FontFace* emoji = getEmojiFace();
    auto& shaper = TextShaper::getInstance();
    auto  glyphs = shaper.shapeText(utf8_text,
                                     face->hb_font_, face->face_id_,
                                     emoji ? emoji->hb_font_ : nullptr,
                                     emoji ? emoji->face_id_ : 0);
    // Text with Hangul in it may be a whole page's, its lines then shaped one at a time:
    // its Japanese and Chinese lines take their ideographs from the other face, so
    // those glyphs too.
    if (hasHangul(utf8_text)) {
        auto others = shaper.shapeText(utf8_text, face->hb_font_, face->face_id_, emoji ? emoji->hb_font_ : nullptr,
                                       emoji ? emoji->face_id_ : 0, 0);
        glyphs.insert(glyphs.end(), others.begin(), others.end());
    }

    // Those not made yet, by the face each was resolved against (the primary, the
    // emoji face or the last-resort face), made a face's at a time.
    std::vector<std::pair<uint32_t, std::vector<uint32_t>>> missing;
    for (const auto& g : glyphs) {
        if (g.glyph_index_ == 0) continue; // uncovered by every face — nothing to add
        if (cache.lookup(g.face_id_, g.glyph_index_)) continue;
        auto it = std::find_if(missing.begin(), missing.end(), [&](const auto& m) { return m.first == g.face_id_; });
        if (it == missing.end()) it = missing.insert(missing.end(), {g.face_id_, {}});
        it->second.push_back(g.glyph_index_);
    }
    for (const auto& [face_id, ids] : missing) {
        FontFace* from = faceForId(face_id, face);
        FT_Face ft = from ? from->ft_face_ : nullptr;
        if (ft) cache.addGlyphs(ft, face_id, ids);
    }
}

float FontManager::measureText(const std::string& utf8_text,
                                float              fontSize) noexcept {
    FontFace* face = getFace("", FontWeight::Regular, FontStyle::Normal);
    if (!face) return static_cast<float>(utf8_text.size()) * fontSize * 0.5f;
    return measureText(utf8_text, fontSize, "", FontWeight::Regular, FontStyle::Normal);
}

float FontManager::measureText(const std::string& utf8_text,
                                float              fontSize,
                                const std::string& family,
                                FontWeight         weight,
                                FontStyle          style) noexcept {
    if (utf8_text.empty()) return 0.0f;

    FontFace* face = getFace(family, weight, style);
    if (!face) return static_cast<float>(utf8_text.size()) * fontSize * 0.5f;

    auto& shaper = TextShaper::getInstance();
    // Measure with the same fallbacks text is drawn with: a glyph the face
    // lacks (←, ⏏) used to measure as nothing, so its button collapsed.
    FontFace* emoji = getEmojiFace();
    auto  glyphs = shaper.shapeText(utf8_text, face->hb_font_, face->face_id_,
                                     emoji ? emoji->hb_font_ : nullptr,
                                     emoji ? emoji->face_id_ : 0);

    float scale = fontSize / GlyphCache::kRefSize;
    float total = 0.0f;
    for (const auto& g : glyphs) total += g.x_advance_ * scale;
    return total;
}

void FontManager::setTextProvider(const void* /*atlas*/, void* /*shaper*/) noexcept {
    // No-op: legacy hook kept for binary compatibility.
}

std::expected<std::string, std::error_code>
FontManager::findFontPath(const std::string& family,
                           bool bold, bool italic) noexcept {
    std::string path = resolveViaFontconfig(
        family,
        bold   ? FontWeight::Bold   : FontWeight::Regular,
        italic ? FontStyle::Italic  : FontStyle::Normal
    );
    if (path.empty())
        return std::unexpected(std::make_error_code(std::errc::no_such_file_or_directory));
    return path;
}

bool FontManager::hasHangul(std::string_view s) noexcept {
    // Three-byte UTF-8 sequences decoded just enough: syllables (AC00–D7A3) and jamo
    // (1100–11FF, 3130–318F).
    for (size_t i = 0; i + 2 < s.size(); ++i) {
        const auto b0 = static_cast<unsigned char>(s[i]);
        if ((b0 & 0xF0) != 0xE0) continue;
        const uint32_t c = ((b0 & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
        if ((c >= 0xAC00 && c <= 0xD7A3) || (c >= 0x1100 && c <= 0x11FF) || (c >= 0x3130 && c <= 0x318F)) return true;
        i += 2;
    }
    return false;
}

} // namespace fbx::xrender
