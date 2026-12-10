#include "xrender/font_atlas.h"
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <atomic>


#include <algorithm>
#include <cmath>
#include <iostream>

namespace fbx::xrender {

// ── Factory ──────────────────────────────────────────────────────────────────

std::unique_ptr<GlyphCache> GlyphCache::create() noexcept {
    auto cache = std::unique_ptr<GlyphCache>(new GlyphCache());
    cache->addPage();
    return cache;
}

// ── Page management ───────────────────────────────────────────────────────────

void GlyphCache::addPage() noexcept {
    AtlasPage pg;
    pg.bitmap.assign(kPageSize * kPageSize, 0u);
    pg.cursor_x  = 1;
    pg.cursor_y  = 1;
    pg.row_height = 0;
    pages_.push_back(std::move(pg));
}

bool GlyphCache::allocateTile(uint32_t w, uint32_t h,
                               uint32_t& out_x, uint32_t& out_y,
                               uint32_t& out_page) noexcept {
    // Try fitting in an existing page.
    for (uint32_t pi = 0; pi < static_cast<uint32_t>(pages_.size()); ++pi) {
        AtlasPage& pg = pages_[pi];

        uint32_t x = pg.cursor_x;
        uint32_t y = pg.cursor_y;
        uint32_t row_height = pg.row_height;

        if (x + w + 1 >= kPageSize) {
            // Wrap to next row.
            x = 1;
            y = pg.cursor_y + pg.row_height + 1;
            row_height = 0;
        }

        // This page is full. (Nothing about it changes: the row height used to be zeroed
        // here, so the next glyph's "next row" began inside the last one and drew over
        // the glyphs there.)
        if (y + h + 1 >= kPageSize) continue;

        pg.row_height = std::max(row_height, h);
        pg.cursor_x = x + w + 1;
        pg.cursor_y = y;

        out_x = x; out_y = y; out_page = pi;
        return true;
    }

    // All existing pages are full — add a new one.
    if (w + 2 >= kPageSize || h + 2 >= kPageSize) {
        std::cerr << "[xrender] GlyphCache: glyph too large for a single page.\n";
        return false;
    }

    addPage();
    uint32_t pi = static_cast<uint32_t>(pages_.size()) - 1;
    AtlasPage& pg = pages_[pi];
    out_x = pg.cursor_x;
    out_y = pg.cursor_y;
    out_page = pi;
    pg.row_height = h;
    pg.cursor_x += w + 1;
    return true;
}

// ── SDF computation ───────────────────────────────────────────────────────────

// The glyph's coverage, upsampled kUp times (bilinear) and cut at half, places its edges
// to a fraction of a pixel; the exact distance from each output pixel's centre to the
// nearest edge, its sign by which side it's on, gives a field whose edges are the
// curves', not stair steps of whole reference pixels.
//
// A distance past `spread` pixels is as good as any further one (the field ends there),
// so only cells that near are looked at, and only from the centres: a page's first paint
// makes hundreds of these, and a transform of every fine cell was most of that.
std::vector<uint8_t> GlyphCache::computeSdf(const FT_Bitmap* bitmap,
                                              int spread) const noexcept {
    const int src_w = static_cast<int>(bitmap->width);
    const int src_h = static_cast<int>(bitmap->rows);
    const int out_w = src_w + spread * 2;
    const int out_h = src_h + spread * 2;
    std::vector<uint8_t> out(static_cast<size_t>(out_w * out_h), 0u);
    if (src_w == 0 || src_h == 0) return out;

    const bool bgra = bitmap->pixel_mode == FT_PIXEL_MODE_BGRA;
    const bool mono = bitmap->pixel_mode == FT_PIXEL_MODE_MONO;
    // Coverage with nothing around it, as far as sampling goes: no bounds checks there.
    const int pad = spread + 1;
    const int cw = src_w + pad * 2;
    std::vector<float> cov(static_cast<size_t>(cw) * (src_h + 2), 0.0f);   // (a row above and one below)
    for (int y = 0; y < src_h; ++y) {
        const uint8_t* row = bitmap->buffer + static_cast<ptrdiff_t>(y) * bitmap->pitch;
        float* dst = cov.data() + static_cast<size_t>(y + 1) * cw + pad;
        for (int x = 0; x < src_w; ++x)
            dst[x] = mono ? ((row[x >> 3] & (0x80 >> (x & 7))) ? 1.0f : 0.0f) : (bgra ? row[x * 4 + 3] : row[x]) / 255.0f;
    }

    // ~0.08 px from the outline; 4 is barely closer and dearer. Odd, so that an output
    // pixel's centre is a fine cell's.
    constexpr int kUp = 3;
    const int hw = out_w * kUp, hh = out_h * kUp;
    // Fine cell centres in source pixel coordinates, between pixel centres.
    const auto fine = [&](int i) { return (static_cast<float>(i) + 0.5f) / kUp - static_cast<float>(spread) - 0.5f; };
    // Each source row upsampled across once; then each fine row is a mix of two of them.
    std::vector<float> across(static_cast<size_t>(src_h + 2) * hw);
    for (int x = 0; x < hw; ++x) {
        const float sx = fine(x);
        const int x0 = static_cast<int>(std::floor(sx));
        const float f = sx - static_cast<float>(x0);
        const float* from = cov.data() + x0 + pad;
        float* dst = across.data() + x;
        for (int sy = 0; sy < src_h + 2; ++sy, from += cw, dst += hw) *dst = from[0] * (1 - f) + from[1] * f;
    }
    // Which side of the edge each fine cell is on, with a cell's margin round them that
    // repeats the nearest (no edge there).
    const int bw = hw + 2;
    std::vector<uint8_t> inside(static_cast<size_t>(bw) * (hh + 2), 0);
    const std::vector<float> none(static_cast<size_t>(hw), 0.0f);
    for (int y = 0; y < hh; ++y) {
        const float sy = fine(y);
        const int y0 = static_cast<int>(std::floor(sy));
        const float fy = sy - static_cast<float>(y0);
        if (y0 + 1 < -1 || y0 > src_h) continue;
        uint8_t* row = inside.data() + static_cast<size_t>(y + 1) * bw + 1;
        const float* a0 = y0 >= -1 ? across.data() + static_cast<size_t>(y0 + 1) * hw : none.data();
        const float* a1 = y0 + 1 <= src_h ? across.data() + static_cast<size_t>(y0 + 2) * hw : none.data();
        for (int x = 0; x < hw; ++x) row[x] = a0[x] * (1 - fy) + a1[x] * fy >= 0.5f;
        row[-1] = row[0];
        row[hw] = row[hw - 1];
    }
    std::copy_n(inside.data() + bw, bw, inside.data());
    std::copy_n(inside.data() + static_cast<size_t>(hh) * bw, bw, inside.data() + static_cast<size_t>(hh + 1) * bw);

    // How far up or down each cell's nearest boundary cell is (one next to a cell of the
    // other side), no further than `reach`: by a sweep down and one up.
    const int reach = spread * kUp;
    const auto far = static_cast<uint8_t>(reach + 1);
    std::vector<uint8_t> rise(static_cast<size_t>(hw) * hh);
    for (int y = 0; y < hh; ++y) {
        const uint8_t* v = inside.data() + static_cast<size_t>(y + 1) * bw + 1;
        uint8_t* dst = rise.data() + static_cast<size_t>(y) * hw;
        for (int x = 0; x < hw; ++x) {
            const bool edge = ((v[x] ^ v[x - 1]) | (v[x] ^ v[x + 1]) | (v[x] ^ v[x - bw]) | (v[x] ^ v[x + bw])) != 0;
            dst[x] = edge ? 0 : far;
        }
        if (y > 0)
            for (int x = 0; x < hw; ++x) dst[x] = std::min<uint8_t>(dst[x], static_cast<uint8_t>(dst[x - hw] + 1));
    }
    for (int y = hh - 2; y >= 0; --y) {
        uint8_t* dst = rise.data() + static_cast<size_t>(y) * hw;
        for (int x = 0; x < hw; ++x) dst[x] = std::min<uint8_t>(dst[x], static_cast<uint8_t>(dst[x + hw] + 1));
    }

    // What each squared distance (in fine cells) comes to in the field, inside and out.
    // (0.5: to the edge beyond the nearest boundary cell.)
    const int most = reach * reach;
    std::vector<uint8_t> field(static_cast<size_t>(most + 1) * 2);
    for (int d2 = 0; d2 <= most; ++d2) {
        const float d = std::sqrt(static_cast<float>(d2)) + 0.5f;
        for (int side = 0; side < 2; ++side) {
            const float dist = (side ? d : -d) / kUp;   // in output pixels, positive inside
            const float normalised = (dist / static_cast<float>(spread)) * 0.5f + 0.5f;
            field[static_cast<size_t>(d2) * 2 + side] = static_cast<uint8_t>(std::clamp(normalised * 255.0f, 0.0f, 255.0f));
        }
    }
    for (int oy = 0; oy < out_h; ++oy) {
        const int y = oy * kUp + kUp / 2;
        const uint8_t* up = rise.data() + static_cast<size_t>(y) * hw;
        const uint8_t* in = inside.data() + static_cast<size_t>(y + 1) * bw + 1;
        uint8_t* dst = out.data() + static_cast<size_t>(oy) * out_w;
        for (int ox = 0; ox < out_w; ++ox) {
            const int x = ox * kUp + kUp / 2;
            int best = std::min(most, up[x] * up[x]);
            // Out to either side, until even a boundary cell straight across is further.
            for (int dx = 1; dx * dx < best; ++dx) {
                int rise_there = far;
                if (x - dx >= 0) rise_there = up[x - dx];
                if (x + dx < hw) rise_there = std::min<int>(rise_there, up[x + dx]);
                best = std::min(best, dx * dx + rise_there * rise_there);
            }
            dst[ox] = field[static_cast<size_t>(best) * 2 + in[x]];
        }
    }
    return out;
}

const GlyphMetric* GlyphCache::lookup(uint32_t face_id,
                                       uint32_t glyph_id) const noexcept {
    auto it = metrics_.find({face_id, glyph_id});
    if (it != metrics_.end()) return &it->second;
    return nullptr;
}

bool GlyphCache::addGlyph(FT_Face ft_face,
                           uint32_t face_id,
                           uint32_t glyph_id) noexcept {
    // Already cached (even if it was an empty/missing glyph).
    if (metrics_.count({face_id, glyph_id})) return true;

    FT_Set_Pixel_Sizes(ft_face, 0, static_cast<FT_UInt>(kRefSize));

    if (FT_Load_Glyph(ft_face, glyph_id, FT_LOAD_DEFAULT)) {
        // Mark as failed so we don't retry on every frame.
        metrics_[{face_id, glyph_id}] = GlyphMetric{};
        return true;
    }

    // Rendered antialiased, then measured (computeSdf): FreeType's own outline SDF is
    // smoother still but several times slower, and glyphs are made on first use.
    if (FT_Render_Glyph(ft_face->glyph, FT_RENDER_MODE_NORMAL) && ft_face->glyph->format != FT_GLYPH_FORMAT_BITMAP) {
        metrics_[{face_id, glyph_id}] = GlyphMetric{};
        return true;
    }
    FT_Bitmap* bm = &ft_face->glyph->bitmap;
    const uint32_t sdfW = bm->width + static_cast<uint32_t>(kSdfSpread * 2);
    const uint32_t sdfH = bm->rows  + static_cast<uint32_t>(kSdfSpread * 2);
    const std::vector<uint8_t> sdf = computeSdf(bm, kSdfSpread);
    const float bearing_x = static_cast<float>(ft_face->glyph->bitmap_left) - static_cast<float>(kSdfSpread);
    const float bearing_y = static_cast<float>(ft_face->glyph->bitmap_top) + static_cast<float>(kSdfSpread);

    uint32_t tx, ty, tp;
    if (!allocateTile(sdfW, sdfH, tx, ty, tp)) return false;

    // Blit SDF into the page bitmap.
    auto& pg = pages_[tp];
    for (uint32_t row = 0; row < sdfH; ++row) {
        for (uint32_t col = 0; col < sdfW; ++col) {
            pg.bitmap[(ty + row) * kPageSize + (tx + col)] =
                sdf[row * sdfW + col];
        }
    }

    // Store metrics (normalised to page size).
    float ps = static_cast<float>(kPageSize);
    metrics_[{face_id, glyph_id}] = GlyphMetric{
        .advance_x_ = static_cast<float>(ft_face->glyph->advance.x >> 6),
        .bearing_x_ = bearing_x,
        .bearing_y_ = bearing_y,
        .width_    = static_cast<float>(sdfW),
        .height_   = static_cast<float>(sdfH),
        .atlas_u_  = static_cast<float>(tx)        / ps,
        .atlas_v_  = static_cast<float>(ty)        / ps,
        .atlas_u2_ = static_cast<float>(tx + sdfW) / ps,
        .atlas_v2_ = static_cast<float>(ty + sdfH) / ps,
        .page_     = tp
    };

    dirty_ = true;
    return true;
}

namespace {

// How many cores, asked when the library loads: an app's sandbox (Capsicum) refuses
// the question later.
const unsigned g_cores = std::max(1u, std::thread::hardware_concurrency());

// Workers for distance fields, made the first time they're wanted and kept: a thread
// that ends inside the sandbox has the C runtime try to open a library for unwinding,
// which the sandbox refuses (sandbox-audit).
class SdfPool {
public:
    static SdfPool& get() {
        static SdfPool* pool = new SdfPool();   // never destroyed: its threads never end
        return *pool;
    }
    // Runs job(i) for i in [0, n), on the workers and this thread; back when all are done.
    void run(size_t n, const std::function<void(size_t)>& job) {
        std::unique_lock<std::mutex> lock(mutex_);
        job_ = &job;
        n_ = n;
        next_ = 0;
        pending_ = n;
        ++round_;
        lock.unlock();
        wake_.notify_all();
        work();
        lock.lock();
        done_.wait(lock, [&] { return pending_ == 0; });
        job_ = nullptr;
    }

private:
    SdfPool() {
        for (unsigned i = 1; i < std::min(g_cores, 8u); ++i) std::thread([this] { loop(); }).detach();
    }
    void loop() {
        uint64_t seen = 0;
        for (;;) {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [&] { return round_ != seen && job_ && next_ < n_; });
            seen = round_;
            lock.unlock();
            work();
        }
    }
    void work() {
        for (;;) {
            std::unique_lock<std::mutex> lock(mutex_);
            if (!job_ || next_ >= n_) return;
            const size_t i = next_++;
            const std::function<void(size_t)>* job = job_;
            lock.unlock();
            (*job)(i);
            lock.lock();
            if (--pending_ == 0) done_.notify_all();
        }
    }
    std::mutex mutex_;
    std::condition_variable wake_, done_;
    const std::function<void(size_t)>* job_ = nullptr;
    size_t n_ = 0, next_ = 0, pending_ = 0;
    uint64_t round_ = 0;
};

}  // namespace

void GlyphCache::addGlyphs(FT_Face ft_face, uint32_t face_id, const std::vector<uint32_t>& glyph_ids) noexcept {
    constexpr size_t kParallelFrom = 6;   // fewer: not worth the threads
    std::vector<uint32_t> todo;
    for (const uint32_t g : glyph_ids)
        if (!metrics_.count({face_id, g}) && std::find(todo.begin(), todo.end(), g) == todo.end()) todo.push_back(g);
    if (todo.size() < kParallelFrom) {
        for (const uint32_t g : todo) addGlyph(ft_face, face_id, g);
        return;
    }
    struct Raster {
        uint32_t glyph = 0;
        bool ok = false;
        std::vector<uint8_t> pixels;
        FT_Bitmap bitmap{};
        float advance = 0, bearing_x = 0, bearing_y = 0;
        std::vector<uint8_t> sdf;
    };
    std::vector<Raster> rasters(todo.size());
    FT_Set_Pixel_Sizes(ft_face, 0, static_cast<FT_UInt>(kRefSize));
    for (size_t i = 0; i < todo.size(); ++i) {
        Raster& r = rasters[i];
        r.glyph = todo[i];
        if (FT_Load_Glyph(ft_face, r.glyph, FT_LOAD_DEFAULT)) continue;
        if (FT_Render_Glyph(ft_face->glyph, FT_RENDER_MODE_NORMAL) && ft_face->glyph->format != FT_GLYPH_FORMAT_BITMAP) continue;
        const FT_Bitmap& bm = ft_face->glyph->bitmap;
        // The slot's bitmap is the next glyph's soon: a copy of it, rows packed.
        const int pitch = bm.pitch < 0 ? -bm.pitch : bm.pitch;
        r.pixels.assign(bm.buffer, bm.buffer + static_cast<size_t>(pitch) * bm.rows);
        r.bitmap = bm;
        r.bitmap.pitch = pitch;
        r.bitmap.buffer = r.pixels.data();
        r.advance = static_cast<float>(ft_face->glyph->advance.x >> 6);
        r.bearing_x = static_cast<float>(ft_face->glyph->bitmap_left) - static_cast<float>(kSdfSpread);
        r.bearing_y = static_cast<float>(ft_face->glyph->bitmap_top) + static_cast<float>(kSdfSpread);
        r.ok = true;
    }
    SdfPool::get().run(rasters.size(), [&](size_t i) {
        if (rasters[i].ok) rasters[i].sdf = computeSdf(&rasters[i].bitmap, kSdfSpread);
    });
    const float ps = static_cast<float>(kPageSize);
    for (const Raster& r : rasters) {
        if (!r.ok) {
            metrics_[{face_id, r.glyph}] = GlyphMetric{};   // so it isn't tried again every frame
            continue;
        }
        const uint32_t sdfW = r.bitmap.width + static_cast<uint32_t>(kSdfSpread * 2);
        const uint32_t sdfH = r.bitmap.rows + static_cast<uint32_t>(kSdfSpread * 2);
        uint32_t tx, ty, tp;
        if (!allocateTile(sdfW, sdfH, tx, ty, tp)) return;
        auto& pg = pages_[tp];
        for (uint32_t row = 0; row < sdfH; ++row)
            std::copy_n(r.sdf.data() + static_cast<size_t>(row) * sdfW, sdfW, pg.bitmap.data() + (ty + row) * kPageSize + tx);
        metrics_[{face_id, r.glyph}] = GlyphMetric{
            .advance_x_ = r.advance,
            .bearing_x_ = r.bearing_x,
            .bearing_y_ = r.bearing_y,
            .width_ = static_cast<float>(sdfW),
            .height_ = static_cast<float>(sdfH),
            .atlas_u_ = static_cast<float>(tx) / ps,
            .atlas_v_ = static_cast<float>(ty) / ps,
            .atlas_u2_ = static_cast<float>(tx + sdfW) / ps,
            .atlas_v2_ = static_cast<float>(ty + sdfH) / ps,
            .page_ = tp,
        };
        dirty_ = true;
    }
}

const std::vector<uint8_t>& GlyphCache::getPageBitmap(uint32_t page) const noexcept {
    static const std::vector<uint8_t> kEmpty;
    if (page >= pages_.size()) return kEmpty;
    return pages_[page].bitmap;
}

} // namespace fbx::xrender
