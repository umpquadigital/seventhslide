#include <catch2/catch_test_macros.hpp>

#include <seventhslide/render/bmd_input.hpp>
#include <seventhslide/render/pixel_pack.hpp>

#include <QByteArray>
#include <QColor>
#include <QImage>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <array>
#include <iterator>

using seventhslide::render::bmd_uyvy_to_image;
using seventhslide::render::encode_yuyv;
using seventhslide::render::pack_yuv422;
using seventhslide::render::video_yuv_matrix;
using seventhslide::render::Yuv422Order;
using seventhslide::render::YuvMatrix;

namespace {

[[nodiscard]] QImage solid(int w, int h, QRgb color)
{
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(color);
    return img;
}

/// ``image`` packed UYVY with no row padding, the way the DeckLink sink packs.
[[nodiscard]] QByteArray uyvy(const QImage& image)
{
    const qsizetype stride = qsizetype(image.width() / 2) * 4;
    QByteArray out(stride * image.height(), '\0');
    if (!pack_yuv422(image, Yuv422Order::Uyvy, YuvMatrix::Bt601, reinterpret_cast<std::uint8_t*>(out.data()),
                     stride)) {
        return {};
    }
    return out;
}

}  // namespace

// The two orders exist because v4l2loopback wants YUYV and DeckLink's
// bmdFormat8BitYUV wants UYVY. Same maths, swapped bytes - which is exactly
// the kind of thing that silently produces a green picture if it drifts.
TEST_CASE("UYVY is YUYV with the pairs swapped", "[render][pixelpack]")
{
    REQUIRE(uyvy(QImage()).isEmpty());

    const QImage red = solid(2, 1, qRgb(255, 0, 0));
    const QByteArray yuyv = encode_yuyv(red);
    const QByteArray uyvy = ::uyvy(red);
    REQUIRE(yuyv.size() == 4);
    REQUIRE(uyvy.size() == 4);

    // YUYV: Y0 U Y1 V   ->   UYVY: U Y0 V Y1
    REQUIRE(uyvy[0] == yuyv[1]);
    REQUIRE(uyvy[1] == yuyv[0]);
    REQUIRE(uyvy[2] == yuyv[3]);
    REQUIRE(uyvy[3] == yuyv[2]);
}

TEST_CASE("UYVY packing writes BT.601 limited black", "[render][pixelpack]")
{
    const QByteArray uyvy = ::uyvy(solid(2, 1, qRgb(0, 0, 0)));
    REQUIRE(uyvy.size() == 4);
    REQUIRE(static_cast<unsigned char>(uyvy[0]) == 128);  // U
    REQUIRE(static_cast<unsigned char>(uyvy[1]) == 16);   // Y0
    REQUIRE(static_cast<unsigned char>(uyvy[2]) == 128);  // V
    REQUIRE(static_cast<unsigned char>(uyvy[3]) == 16);   // Y1
}

TEST_CASE("4:2:2 packing forces an even width", "[render][pixelpack]")
{
    // 4:2:2 shares chroma across a pair, so an odd width cannot be carried.
    const QByteArray odd = encode_yuyv(solid(3, 2, qRgb(0, 0, 0)));
    REQUIRE(odd.size() == 2 * 2 * 2);  // width floored to 2, two rows
}

// The stride-aware entry point is why this module exists: a DeckLink frame
// buffer pads its rows, so packing tight and copying again would be wrong as
// well as wasteful.
TEST_CASE("pack_yuv422 honours a padded destination stride", "[render][pixelpack]")
{
    const QImage red = solid(2, 2, qRgb(255, 0, 0));
    constexpr qsizetype k_stride = 16;  // 4 bytes of pixel, 12 of padding
    QByteArray buf(k_stride * 2, '\0');
    auto* dst = reinterpret_cast<std::uint8_t*>(buf.data());

    REQUIRE(pack_yuv422(red, Yuv422Order::Uyvy, YuvMatrix::Bt601, dst, k_stride));

    const QByteArray tight = uyvy(red);
    REQUIRE(tight.size() == 8);
    for (int row = 0; row < 2; ++row) {
        for (int i = 0; i < 4; ++i) {
            REQUIRE(buf[k_stride * row + i] == tight[4 * row + i]);
        }
        // Padding past the row must be left alone, not written through.
        REQUIRE(buf[k_stride * row + 4] == '\0');
    }
}

TEST_CASE("pack_yuv422 refuses a stride too narrow for the row", "[render][pixelpack]")
{
    const QImage img = solid(4, 1, qRgb(0, 0, 0));
    QByteArray buf(64, '\0');
    auto* dst = reinterpret_cast<std::uint8_t*>(buf.data());
    REQUIRE_FALSE(pack_yuv422(img, Yuv422Order::Yuyv, YuvMatrix::Bt601, dst, 7));  // needs 8
    REQUIRE(pack_yuv422(img, Yuv422Order::Yuyv, YuvMatrix::Bt601, dst, 8));
    REQUIRE_FALSE(pack_yuv422(QImage(), Yuv422Order::Yuyv, YuvMatrix::Bt601, dst, 8));
    REQUIRE_FALSE(pack_yuv422(img, Yuv422Order::Yuyv, YuvMatrix::Bt601, nullptr, 8));
}

// What DeckLink sends as YUV comes back from a DeckLink input as it was: the
// output packs in the matrix the input decodes with, HD and SD alike.
TEST_CASE("DeckLink's YUV round-trips in its standard's matrix", "[render][pixelpack][bmd]")
{
    CHECK(video_yuv_matrix(1080) == YuvMatrix::Bt709);
    CHECK(video_yuv_matrix(720) == YuvMatrix::Bt709);
    CHECK(video_yuv_matrix(576) == YuvMatrix::Bt601);

    const QRgb colours[] = {qRgb(255, 0, 0),     qRgb(0, 255, 0),     qRgb(0, 0, 255),
                            qRgb(255, 255, 0),   qRgb(0, 255, 255),   qRgb(255, 0, 255),
                            qRgb(255, 255, 255), qRgb(0, 0, 0),       qRgb(128, 128, 128),
                            qRgb(200, 60, 30),   qRgb(40, 180, 90),   qRgb(70, 90, 210)};
    constexpr int k_band = 16;  // each colour a band of whole chroma pairs
    for (const int height : {1080, 576}) {
        const int width = height == 1080 ? 1920 : 720;
        QImage image(width, height, QImage::Format_RGB32);
        for (int y = 0; y < height; ++y) {
            auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
            for (int x = 0; x < width; ++x) {
                line[x] = colours[(x / k_band) % std::size(colours)];
            }
        }
        const int stride = width * 2;
        QByteArray packed(qsizetype(stride) * height, '\0');
        auto* dst = reinterpret_cast<std::uint8_t*>(packed.data());
        REQUIRE(pack_yuv422(image, Yuv422Order::Uyvy, video_yuv_matrix(height), dst, stride));
        const QImage back = bmd_uyvy_to_image(dst, width, height, stride);
        REQUIRE(back.size() == image.size());

        for (std::size_t i = 0; i < std::size(colours); ++i) {
            const QColor want(colours[i]);
            const QColor got = back.pixelColor(int(i) * k_band + 4, height / 2);
            INFO("height " << height << ", colour " << i << ": " << got.red() << ","
                           << got.green() << "," << got.blue());
            CHECK(std::abs(got.red() - want.red()) <= 2);
            CHECK(std::abs(got.green() - want.green()) <= 2);
            CHECK(std::abs(got.blue() - want.blue()) <= 2);
        }
    }

    // HD packed in BT.601 comes back as another colour.
    QImage red(1920, 1080, QImage::Format_RGB32);
    red.fill(qRgb(255, 0, 0));
    QByteArray packed(qsizetype(1920 * 2) * 1080, '\0');
    auto* dst = reinterpret_cast<std::uint8_t*>(packed.data());
    REQUIRE(pack_yuv422(red, Yuv422Order::Uyvy, YuvMatrix::Bt601, dst, 1920 * 2));
    CHECK(QColor(bmd_uyvy_to_image(dst, 1920, 1080, 1920 * 2).pixel(8, 8)).green() > 10);
}

namespace {

using seventhslide::render::BgraAlpha;
using seventhslide::render::encode_yuyv_into;
using seventhslide::render::write_bgra;

/// A ``w`` by ``h`` picture in ``format``: an opaque row, a clear row, a row
/// sweeping alpha from 1 to 254, then rows of anything. For RGB32 the fourth
/// byte is anything too, as a picture drawn by another can leave it.
[[nodiscard]] QImage mixed(QImage::Format format, int w, int h)
{
    std::uint32_t seed = 12345U;
    const auto next = [&seed] {
        seed = seed * 1664525U + 1013904223U;
        return seed >> 8;
    };
    const bool premultiplied = format == QImage::Format_ARGB32_Premultiplied;
    const bool direct = premultiplied || format == QImage::Format_ARGB32
                        || format == QImage::Format_RGB32;
    QImage img(w, h, direct ? format : QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < h; ++y) {
        auto* line = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < w; ++x) {
            int a = int(next() & 0xff);
            if (y == 0) {
                a = 255;
            } else if (y == 1) {
                a = 0;
            } else if (y == 2) {
                a = 1 + (x * 253) / std::max(1, w - 1);
            }
            int r = int(next() & 0xff);
            int g = int(next() & 0xff);
            int b = int(next() & 0xff);
            if (premultiplied || !direct) {
                r = a == 0 ? 0 : r % (a + 1);
                g = a == 0 ? 0 : g % (a + 1);
                b = a == 0 ? 0 : b % (a + 1);
            }
            line[x] = qRgba(r, g, b, a);
        }
    }
    return direct ? img : img.convertToFormat(format);
}

/// ``image`` over black: premultiplied, with alpha 255.
[[nodiscard]] QImage over_black(const QImage& image)
{
    QImage out = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < out.height(); ++y) {
        auto* line = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < out.width(); ++x) {
            line[x] |= 0xff000000U;
        }
    }
    return out.reinterpretAsFormat(QImage::Format_RGB32) ? out : QImage();
}

const QImage::Format k_formats[] = {
    QImage::Format_ARGB32_Premultiplied, QImage::Format_ARGB32, QImage::Format_RGB32,
    QImage::Format_RGBA8888,             QImage::Format_RGB888, QImage::Format_Grayscale8,
};

}  // namespace

TEST_CASE("pack_yuv422 packs any picture over black, byte for byte", "[render][pixelpack]")
{
    for (const auto format : k_formats) {
        for (const int width : {1, 2, 37, 64}) {
            const QImage image = mixed(format, width, 9);
            INFO("format " << int(format) << ", width " << width);
            for (const auto order : {Yuv422Order::Yuyv, Yuv422Order::Uyvy}) {
                const qsizetype stride = qsizetype(width + 1) / 2 * 4 + 6;
                QByteArray got(stride * 9, '\x5a');
                QByteArray want(stride * 9, '\x5a');
                REQUIRE(pack_yuv422(image, order, YuvMatrix::Bt709,
                                    reinterpret_cast<std::uint8_t*>(got.data()), stride));
                REQUIRE(pack_yuv422(over_black(image), order, YuvMatrix::Bt709,
                                    reinterpret_cast<std::uint8_t*>(want.data()), stride));
                CHECK(got == want);
            }
        }
    }
}

TEST_CASE("write_bgra writes the premultiplied picture, Qt's straight copy of it, or it over "
          "black, and clears the rest",
          "[render][pixelpack]")
{
    for (const auto format : k_formats) {
        for (const auto alpha : {BgraAlpha::Opaque, BgraAlpha::Straight, BgraAlpha::Premultiplied}) {
            const QImage image = mixed(format, 37, 9);
            const QImage painted = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            const QImage want =
                alpha == BgraAlpha::Opaque     ? over_black(painted)
                : alpha == BgraAlpha::Straight ? painted.convertToFormat(QImage::Format_ARGB32)
                                               : painted;
            REQUIRE_FALSE(want.isNull());
            INFO("format " << int(format) << ", alpha " << int(alpha));

            // Rows padded past the picture, and more rows than it has.
            const qsizetype stride = 37 * 4 + 12;
            QByteArray padded(stride * 12, '\xab');
            auto* dst = reinterpret_cast<std::uint8_t*>(padded.data());
            REQUIRE(write_bgra(image, alpha, dst, stride, 12));
            for (int y = 0; y < 12; ++y) {
                const std::uint8_t* row = dst + stride * y;
                const qsizetype covered = y < 9 ? 37 * 4 : 0;
                if (covered > 0) {
                    CHECK(std::memcmp(row, want.constScanLine(y), std::size_t(covered)) == 0);
                }
                for (qsizetype i = covered; i < stride; ++i) {
                    REQUIRE(row[i] == 0);
                }
            }

            // A row narrower than the picture's takes what fits; fewer rows
            // than it has take those.
            const qsizetype narrow = 30 * 4;
            QByteArray cut(narrow * 5, '\xab');
            dst = reinterpret_cast<std::uint8_t*>(cut.data());
            REQUIRE(write_bgra(image, alpha, dst, narrow, 5));
            for (int y = 0; y < 5; ++y) {
                CHECK(std::memcmp(dst + narrow * y, want.constScanLine(y), std::size_t(narrow))
                      == 0);
            }
        }
    }
    CHECK_FALSE(write_bgra(QImage(), BgraAlpha::Straight, nullptr, 0, 0));
}

// What the compositor paints is premultiplied. A 50% white pixel is mid grey
// over black, and only straight alpha makes its colour white.
TEST_CASE("A half see-through pixel is mid grey over black, white straight, and as painted "
          "premultiplied",
          "[render][pixelpack]")
{
    QImage half(2, 1, QImage::Format_ARGB32_Premultiplied);
    half.fill(qRgba(128, 128, 128, 128));
    const auto bgra = [&half](BgraAlpha alpha) {
        QRgb out[2] = {};
        REQUIRE(write_bgra(half, alpha, reinterpret_cast<std::uint8_t*>(out), 8, 1));
        return out[0];
    };
    CHECK(bgra(BgraAlpha::Opaque) == 0xff808080U);
    CHECK(bgra(BgraAlpha::Straight) == 0x80ffffffU);
    CHECK(bgra(BgraAlpha::Premultiplied) == 0x80808080U);

    const QByteArray grey = encode_yuyv(solid(2, 1, qRgb(128, 128, 128)));
    CHECK(encode_yuyv(half) == grey);
}

TEST_CASE("encode_yuyv_into packs into the buffer it is given", "[render][pixelpack]")
{
    const QImage first = mixed(QImage::Format_ARGB32_Premultiplied, 37, 9);
    const QImage second = mixed(QImage::Format_RGB32, 37, 9);
    QByteArray out;
    REQUIRE(encode_yuyv_into(first, out));
    CHECK(out == encode_yuyv(first));
    const char* memory = out.constData();
    REQUIRE(encode_yuyv_into(second, out));
    CHECK(out == encode_yuyv(second));
    CHECK(out.constData() == memory);
    // An unusable picture leaves it empty.
    CHECK_FALSE(encode_yuyv_into(QImage(), out));
    CHECK(out.isEmpty());
}

TEST_CASE("4:2:2 is each pixel through its matrix, clamped, with the even pixel's chroma",
          "[render][pixelpack]")
{
    // Pairs of each channel's every value alone, and of the corners of the
    // color cube, where every sum is at an end; and noise.
    QImage image(512, 5, QImage::Format_RGB32);
    std::uint32_t seed = 1;
    for (int x = 0; x < image.width(); ++x) {
        seed = seed * 1664525U + 1013904223U;
        const int value = x / 2;
        image.setPixel(x, 0, qRgb(value, 0, 0));
        image.setPixel(x, 1, qRgb(0, value, 0));
        image.setPixel(x, 2, qRgb(0, 0, value));
        image.setPixel(x, 3, seed | 0xff000000U);
        image.setPixel(x, 4, qRgb((value & 1) * 255, (value >> 1 & 1) * 255, (value >> 2 & 1) * 255));
    }
    struct Matrix {
        YuvMatrix name;
        int rows[3][3];
    };
    const Matrix matrices[] = {
        {YuvMatrix::Bt601, {{66, 129, 25}, {-38, -74, 112}, {112, -94, -18}}},
        {YuvMatrix::Bt709, {{47, 157, 16}, {-26, -86, 112}, {112, -102, -10}}},
    };
    for (const Matrix& matrix : matrices) {
        // Part 0 is Y, 1 U and 2 V.
        const auto part = [&matrix](QRgb color, int index) {
            const int* k = matrix.rows[index];
            const int sum = k[0] * qRed(color) + k[1] * qGreen(color) + k[2] * qBlue(color);
            return std::clamp(((sum + 128) >> 8) + (index == 0 ? 16 : 128), 0, 255);
        };
        for (const int width : {1, 2, 3, 7, 8, 16, 31, 33, 40, 511, 512}) {
            const int pairs = std::max(1, width / 2);
            for (const auto order : {Yuv422Order::Yuyv, Yuv422Order::Uyvy}) {
                INFO("width " << width << ", BT.709 " << (matrix.name == YuvMatrix::Bt709)
                              << ", YUYV " << (order == Yuv422Order::Yuyv));
                QByteArray want;
                for (int y = 0; y < image.height(); ++y) {
                    for (int i = 0; i < pairs; ++i) {
                        const QRgb even = image.pixel(2 * i, y);
                        const QRgb odd = image.pixel(std::min(2 * i + 1, width - 1), y);
                        const int y0 = part(even, 0);
                        const int y1 = part(odd, 0);
                        const int u = part(even, 1);
                        const int v = part(even, 2);
                        for (const int byte : order == Yuv422Order::Yuyv
                                                  ? std::array{y0, u, y1, v}
                                                  : std::array{u, y0, v, y1}) {
                            want.append(static_cast<char>(byte));
                        }
                    }
                }
                QByteArray got(want.size(), '\0');
                REQUIRE(pack_yuv422(image.copy(0, 0, width, image.height()), order, matrix.name,
                                    reinterpret_cast<std::uint8_t*>(got.data()),
                                    qsizetype(pairs) * 4));
                CHECK(got == want);
            }
        }
    }
}
