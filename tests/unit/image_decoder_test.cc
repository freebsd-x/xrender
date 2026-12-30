// JPEG pictures (src/image_decoder.cc) and which way up they go (exif_orientation.h).
#include "xrender/exif_orientation.h"
#include "xrender/image_decoder.h"

#include <gtest/gtest.h>
#include <cstdio>
#include <fstream>
#include <jpeglib.h>
#include <string>
#include <unistd.h>
#include <vector>

using fbx::xrender::ImageData;
using fbx::xrender::ImageDecoder;
using fbx::xrender::exifOrientation;

namespace {

std::vector<uint8_t> exif(uint8_t orientation) {
    std::vector<uint8_t> d = {'E','x','i','f',0,0, 'M','M',0,42, 0,0,0,8, 0,1,
                              0x01,0x12, 0,3, 0,0,0,1, 0,orientation,0,0, 0,0,0,0};
    return d;
}

// Left half red, right half blue; its own path, named as said.
std::string makeJpeg(uint32_t w, uint32_t h, int orientation = 0, const char* ext = "jpg", bool progressive = false) {
    static int n = 0;
    const std::string path = testing::TempDir() + "fbx-jpeg-" + std::to_string(::getpid()) + "-" + std::to_string(n++) + "." + ext;
    FILE* fp = std::fopen(path.c_str(), "wb");
    jpeg_compress_struct c; jpeg_error_mgr e;
    c.err = jpeg_std_error(&e); jpeg_create_compress(&c); jpeg_stdio_dest(&c, fp);
    c.image_width = w; c.image_height = h; c.input_components = 3; c.in_color_space = JCS_RGB;
    jpeg_set_defaults(&c); jpeg_set_quality(&c, 95, TRUE);
    if (progressive) jpeg_simple_progression(&c);
    jpeg_start_compress(&c, TRUE);
    if (orientation) { auto x = exif(static_cast<uint8_t>(orientation)); jpeg_write_marker(&c, JPEG_APP0 + 1, x.data(), static_cast<unsigned>(x.size())); }
    std::vector<uint8_t> row(w * 3);
    for (uint32_t x = 0; x < w; ++x) row[x * 3 + (x < w / 2 ? 0 : 2)] = 255;
    JSAMPROW r = row.data();
    while (c.next_scanline < h) jpeg_write_scanlines(&c, &r, 1);
    jpeg_finish_compress(&c); jpeg_destroy_compress(&c); std::fclose(fp);
    return path;
}

char at(const ImageData& i, uint32_t x, uint32_t y) {
    const uint8_t* p = &i.pixels_[(static_cast<size_t>(y) * i.width_ + x) * 4];
    if (p[3] != 255) return '?';
    return p[0] > 200 && p[2] < 60 ? 'r' : p[2] > 200 && p[0] < 60 ? 'b' : '?';
}

}  // namespace

TEST(JpegDecoder, ColoursAndSize) {
    for (bool progressive : {false, true}) {
        const auto path = makeJpeg(64, 32, 0, "jpg", progressive);
        auto img = ImageDecoder::decode(path, 1920, 1080);
        ASSERT_TRUE(img.has_value());
        EXPECT_EQ(img->width_, 64u); EXPECT_EQ(img->height_, 32u);
        EXPECT_EQ(at(*img, 8, 16), 'r'); EXPECT_EQ(at(*img, 56, 16), 'b');
        std::remove(path.c_str());
    }
}

TEST(JpegDecoder, KnownByItsContentsNotItsName) {
    const auto path = makeJpeg(64, 32, 0, "png");
    EXPECT_TRUE(ImageDecoder::decode(path).has_value());
    std::remove(path.c_str());
}

TEST(JpegDecoder, TurnedAsTheCameraWasHeld) {
    // Where the red (stored on the left) ends up.
    struct { int o; uint32_t w, h, rx, ry, bx, by; } cases[] = {
        {1, 64, 32,  8, 16, 56, 16}, {2, 64, 32, 56, 16,  8, 16}, {3, 64, 32, 56, 16,  8, 16}, {4, 64, 32,  8, 16, 56, 16},
        {5, 32, 64, 16,  8, 16, 56}, {6, 32, 64, 16,  8, 16, 56}, {7, 32, 64, 16, 56, 16,  8}, {8, 32, 64, 16, 56, 16,  8}};
    for (const auto& t : cases) {
        const auto path = makeJpeg(64, 32, t.o);
        auto img = ImageDecoder::decode(path);
        ASSERT_TRUE(img.has_value()) << t.o;
        EXPECT_EQ(img->width_, t.w) << t.o; EXPECT_EQ(img->height_, t.h) << t.o;
        EXPECT_EQ(at(*img, t.rx, t.ry), 'r') << t.o; EXPECT_EQ(at(*img, t.bx, t.by), 'b') << t.o;
        std::remove(path.c_str());
    }
}

TEST(JpegDecoder, AVeryLargeOneComesOutSmaller) {
    const auto path = makeJpeg(8000, 400);
    auto img = ImageDecoder::decode(path);
    ASSERT_TRUE(img.has_value());
    EXPECT_LE(img->width_, 4096u); EXPECT_GT(img->width_, 3500u);
    EXPECT_NEAR(static_cast<double>(img->width_) / img->height_, 20.0, 0.2);
    std::remove(path.c_str());
}

TEST(JpegDecoder, DamagedOnesDontCrash) {
    const auto path = makeJpeg(64, 64, 6);
    std::vector<uint8_t> whole(1 << 16);
    FILE* fp = std::fopen(path.c_str(), "rb"); whole.resize(std::fread(whole.data(), 1, whole.size(), fp)); std::fclose(fp);
    for (size_t cut = 0; cut < whole.size(); cut += 7) {          // cut short
        fp = std::fopen(path.c_str(), "wb"); std::fwrite(whole.data(), 1, cut, fp); std::fclose(fp);
        (void)ImageDecoder::decodeJpeg(path);
    }
    for (size_t i = 2; i < whole.size(); i += 3) {                // one byte wrong
        auto bad = whole; bad[i] ^= 0xFF;
        fp = std::fopen(path.c_str(), "wb"); std::fwrite(bad.data(), 1, bad.size(), fp); std::fclose(fp);
        (void)ImageDecoder::decodeJpeg(path);
    }
    fp = std::fopen(path.c_str(), "wb"); std::fwrite("\xFF\xD8\xFF", 1, 3, fp); std::fclose(fp);
    EXPECT_FALSE(ImageDecoder::decode(path).has_value());
    std::remove(path.c_str());
    EXPECT_FALSE(ImageDecoder::decodeJpeg(path).has_value());      // not there
}

// #39: a picture already read (the Files service reads it; the desktop is sandboxed).
TEST(DecodeBytes, AJpegOrAPngFromMemory) {
    const auto path = makeJpeg(64, 32, 6);
    std::string bytes;
    { FILE* fp = std::fopen(path.c_str(), "rb"); char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof(b), fp)) > 0) bytes.append(b, n); std::fclose(fp); }
    auto img = ImageDecoder::decodeBytes(bytes);
    ASSERT_TRUE(img.has_value());
    EXPECT_EQ(img->width_, 32u); EXPECT_EQ(img->height_, 64u);    // turned, as from a file
    EXPECT_EQ(at(*img, 16, 8), 'r');
    for (size_t cut = 0; cut < bytes.size(); cut += 13) (void)ImageDecoder::decodeBytes(bytes.substr(0, cut));   // cut short
    EXPECT_FALSE(ImageDecoder::decodeBytes("not a picture at all").has_value());
    EXPECT_FALSE(ImageDecoder::decodeBytes("").has_value());
    std::string png("\x89PNG\r\n\x1a\n", 8);
    EXPECT_FALSE(ImageDecoder::decodeBytes(png + "broken").has_value());
    std::remove(path.c_str());
}

TEST(ExifOrientation, ReadsBothByteOrdersAndDistrustsOffsets) {
    auto d = exif(6);
    EXPECT_EQ(exifOrientation(d.data(), d.size()), 6);
    const uint8_t little[] = {'E','x','i','f',0,0, 'I','I',42,0, 8,0,0,0, 1,0, 0x12,0x01, 3,0, 1,0,0,0, 8,0,0,0};
    EXPECT_EQ(exifOrientation(little, sizeof(little)), 8);
    for (size_t n = 0; n < d.size(); ++n) {                        // cut short, in a buffer of just that size
        std::vector<uint8_t> part(d.begin(), d.begin() + static_cast<long>(n));
        const int o = exifOrientation(part.data(), part.size());
        EXPECT_TRUE(o == 1 || o == 6);
    }
    for (uint8_t v : {0, 9, 255}) { auto b = exif(v); EXPECT_EQ(exifOrientation(b.data(), b.size()), 1); }
    auto far = exif(6); far[10] = far[11] = far[12] = far[13] = 0xFF;
    EXPECT_EQ(exifOrientation(far.data(), far.size()), 1);
    EXPECT_EQ(exifOrientation(nullptr, 0), 1);
}

TEST(DecodeFile, ADrawingWhateverTheCaseOfItsEnding) {
    for (const char* end : {".svg", ".SVG", ".Svg"}) {
        const std::string path = "/tmp/fbx-decoder-" + std::to_string(::getpid()) + end;
        std::ofstream(path) << R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 8 8"><rect width="8" height="8" fill="#f00"/></svg>)";
        const auto r = ImageDecoder::decode(path, 8, 8);
        ::unlink(path.c_str());
        ASSERT_TRUE(r) << end;
        EXPECT_EQ(r->pixels_[0], 255) << end;
    }
}
