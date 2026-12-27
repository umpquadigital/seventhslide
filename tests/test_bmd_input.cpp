// DeckLink input: the card's 8-bit YUV as RGB, in HD's matrix and SD's.

#include <catch2/catch_test_macros.hpp>

#include "pixel_compare.hpp"

#include <seventhslide/render/bmd_input.hpp>
#include <seventhslide/render/deinterlace.hpp>

#include <cstdint>
#include <vector>

using seventhslide::render::bmd_uyvy_to_image;
using seventhslide::test::centre;
using seventhslide::test::nearly_rgb;

namespace {

/// ``width`` x ``height`` of one 4:2:2 colour (U Y V Y), rows padded.
std::vector<std::uint8_t> uyvy(int width, int height, int row_bytes, std::uint8_t y, std::uint8_t u,
                               std::uint8_t v)
{
    std::vector<std::uint8_t> out(static_cast<std::size_t>(row_bytes) * height, 0);
    for (int row = 0; row < height; ++row) {
        auto* p = out.data() + static_cast<std::ptrdiff_t>(row) * row_bytes;
        for (int x = 0; x < width; x += 2, p += 4) {
            p[0] = u;
            p[1] = y;
            p[2] = v;
            p[3] = y;
        }
    }
    return out;
}

} // namespace

TEST_CASE("A DeckLink input's YUV becomes RGB in its standard's colours", "[render][bmd][live]")
{
    const auto shown = [](int width, int height, std::uint8_t y, std::uint8_t u, std::uint8_t v) {
        const int row_bytes = width * 2 + 64;
        return centre(bmd_uyvy_to_image(uyvy(width, height, row_bytes, y, u, v).data(), width, height,
                                        row_bytes))
            .rgb();
    };
    // HD (BT.709), video range: white, black, and red.
    CHECK(nearly_rgb(shown(1280, 720, 235, 128, 128), 255, 255, 255, 3));
    CHECK(nearly_rgb(shown(1280, 720, 16, 128, 128), 0, 0, 0, 3));
    CHECK(nearly_rgb(shown(1280, 720, 63, 102, 240), 255, 0, 0, 3));
    // SD (BT.601): red has other numbers.
    CHECK(nearly_rgb(shown(720, 486, 81, 90, 240), 255, 0, 0, 3));
    // An odd width keeps its last column; nonsense is no picture.
    {
        const auto grey = uyvy(7, 2, 16, 126, 128, 128);
        const QImage out = bmd_uyvy_to_image(grey.data(), 7, 2, 16);
        REQUIRE(out.width() == 7);
        CHECK(out.pixelColor(6, 1) == out.pixelColor(0, 0));
        CHECK(bmd_uyvy_to_image(nullptr, 7, 2, 16).isNull());
        CHECK(bmd_uyvy_to_image(grey.data(), 7, 2, 4).isNull());
    }
}

TEST_CASE("An interlaced picture is made whole from its upper field", "[render][live]")
{
    // Fields caught apart: white on the even lines, black on the odd.
    QImage picture(4, 5, QImage::Format_RGB32);
    for (int y = 0; y < picture.height(); ++y) {
        const QRgb shade = y % 2 == 0 ? qRgb(200, 100, 50) : qRgb(0, 0, 0);
        for (int x = 0; x < picture.width(); ++x) {
            picture.setPixel(x, y, shade);
        }
    }
    picture.setPixel(1, 2, qRgb(100, 50, 250));
    seventhslide::render::deinterlace(picture);
    // The upper field kept; the lower made from it, each line the mean of
    // its neighbours (the last its one above).
    CHECK(picture.pixel(0, 0) == qRgb(200, 100, 50));
    CHECK(picture.pixel(0, 1) == qRgb(200, 100, 50));
    CHECK(picture.pixel(1, 1) == qRgb(150, 75, 150));
    CHECK(picture.pixel(1, 2) == qRgb(100, 50, 250));
    CHECK(picture.pixel(1, 3) == qRgb(150, 75, 150));
    CHECK(picture.pixel(3, 4) == qRgb(200, 100, 50));
    CHECK(qAlpha(picture.pixel(2, 3)) == 255);
}
