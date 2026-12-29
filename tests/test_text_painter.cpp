#include <catch2/catch_test_macros.hpp>

#include "font_fixtures.hpp"
#include "pixel_compare.hpp"
#include "scene_frame_helpers.hpp"
#include "scene_object_helpers.hpp"

#include <seventhslide/fonts/font_registry.hpp>
#include <seventhslide/layout/chords.hpp>
#include <seventhslide/layout/qt_font_faces.hpp>
#include <seventhslide/layout/overlay_layout.hpp>
#include <seventhslide/layout/qt_text_measurer.hpp>
#include <seventhslide/render/element_raster_cache.hpp>
#include <seventhslide/render/scene_compositor.hpp>
#include <seventhslide/render/text_painter.hpp>
#include <seventhslide/scene/scene_frame.hpp>
#include <seventhslide/scene/text_metrics.hpp>

#include <QDate>
#include <QDateTime>
#include <QImage>
#include <QPainter>
#include <QPointF>
#include <QRect>
#include <QSize>
#include <QTime>

#include <algorithm>
#include <functional>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>

using seventhslide::layout::OverlayBox;
using seventhslide::layout::parse_chord_line;
using seventhslide::model::RichLine;
using seventhslide::model::TextSpan;
using seventhslide::render::paint_overlay_box;
using seventhslide::render::paint_text_content;
using seventhslide::render::render_scene_frame_image;
using seventhslide::scene::ClockReading;
using seventhslide::scene::SceneFrame;
using seventhslide::scene::SceneMode;
using seventhslide::scene::SceneTextContent;
using seventhslide::scene::SceneTextLine;
using seventhslide::test::count_ink;
using seventhslide::test::count_pixels;
using seventhslide::test::ink_box;
using seventhslide::test::make_line_box;
using seventhslide::test::near_black;
using seventhslide::test::plain_frame;
using seventhslide::test::solid_image;

namespace {

[[nodiscard]] QImage paint_onto_black(const std::function<void(QPainter&)>& paint, QSize size = {800, 400})
{
    QImage img = solid_image(size, Qt::black);
    QPainter p(&img);
    paint(p);
    p.end();
    return img;
}

[[nodiscard]] bool any_ink_in(const QImage& img, int x0, int y0, int x1, int y1)
{
    return seventhslide::test::count_ink_in(img, QRect(x0, y0, x1 - x0, y1 - y0)) > 0;
}

[[nodiscard]] bool any_ink_outside(const QImage& img, int x0, int y0, int x1, int y1)
{
    return count_ink(img) > seventhslide::test::count_ink_in(img, QRect(x0, y0, x1 - x0, y1 - y0));
}

[[nodiscard]] QPointF ink_centroid(const QImage& img)
{
    QPointF sum;
    double n = 0;
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            if (!near_black(img.pixel(x, y), 8)) {
                sum += QPointF(x, y);
                n += 1;
            }
        }
    }
    REQUIRE(n > 0);
    return sum / n;
}

/// ``words`` in white from the top left of a box ``width`` by ``height``.
[[nodiscard]] SceneTextContent sample_text(const std::string& family, int size, bool bold, const std::string& words,
                                           int width, int height)
{
    return make_line_box({.width = width,
                          .height = height,
                          .font_family = family,
                          .font_size = size,
                          .bold = bold,
                          .align = "left",
                          .valign = "top"},
                         words);
}

/// A Freeform frame with one clock on it, a 24-hour one 10 px from the top left.
[[nodiscard]] SceneFrame clock_frame(int font_size)
{
    auto clock = seventhslide::test::scene_clock();
    clock.x = 10;
    clock.y = 10;
    clock.font_size = font_size;
    clock.clock_24h = true;
    auto frame = plain_frame(SceneMode::Freeform, 400, 300);
    frame.objects.push_back({.object = std::move(clock)});
    return frame;
}

/// The white in ``img``, as so many wholly white pixels.
[[nodiscard]] double ink_mass(const QImage& img)
{
    double sum = 0;
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            sum += qRed(img.pixel(x, y));
        }
    }
    return sum / 255.0;
}

/// ``content`` painted at ``scale``, as slides are unless ``hints`` say otherwise.
[[nodiscard]] QImage paint_scaled(const SceneTextContent& content, const seventhslide::layout::QtFontFaces& faces,
                                  double scale, QSize size,
                                  QPainter::RenderHints hints = QPainter::TextAntialiasing | QPainter::Antialiasing)
{
    return paint_onto_black(
        [&](QPainter& p) {
            p.setRenderHints(hints);
            p.scale(scale, scale);
            paint_text_content(p, content, {.faces = &faces});
        },
        size);
}

constexpr double k_preview_scale = 320.0 / 1920.0;

/// The ink of ``content`` in the operator's preview, over that of its output
/// scaled down to the preview's size.
[[nodiscard]] double preview_ink_ratio(const SceneTextContent& content, const seventhslide::layout::QtFontFaces& faces)
{
    const double output = ink_mass(paint_scaled(content, faces, 1.0, {1920, 222})
                                       .scaled(320, 37, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    REQUIRE(output > 0.0);
    return ink_mass(paint_scaled(content, faces, k_preview_scale, {320, 37})) / output;
}

}  // namespace

TEST_CASE("paint_text_content draws ink with clip/align/valign", "[render]")
{
    SECTION("overflow is clipped to the box")
    {
        const auto text = make_line_box(
            {.x = 40, .y = 40, .width = 80, .height = 36, .font_size = 64, .align = "left", .valign = "top"},
            "CLIPME");
        const QImage img = paint_onto_black([&](QPainter& p) { paint_text_content(p, text); }, {240, 180});

        REQUIRE(any_ink_in(img, 40, 40, 120, 76));
        REQUIRE_FALSE(any_ink_outside(img, 40, 40, 120, 76));
    }

    SECTION("left vs right align shifts ink")
    {
        auto paint_align = [](const std::string& align) {
            const auto text = make_line_box({.width = 400, .height = 120, .font_size = 40, .align = align}, "Align");
            return paint_onto_black([&](QPainter& p) { paint_text_content(p, text); }, {400, 120});
        };

        const QImage left = paint_align("left");
        const QImage right = paint_align("right");
        REQUIRE(ink_centroid(left).x() < ink_centroid(right).x() - 40.0);
    }

    SECTION("top vs bottom valign shifts ink")
    {
        auto paint_valign = [](const std::string& valign) {
            const auto text = make_line_box({.width = 300, .height = 240, .font_size = 36, .valign = valign}, "Vert");
            return paint_onto_black([&](QPainter& p) { paint_text_content(p, text); }, {300, 240});
        };

        const QImage top = paint_valign("top");
        const QImage bottom = paint_valign("bottom");
        REQUIRE(ink_centroid(top).y() < ink_centroid(bottom).y() - 40.0);
    }
}

TEST_CASE("A body box's fill and line paint behind its words", "[render][fill][line]")
{
    auto frame = plain_frame(SceneMode::Song, 400, 200, "#000000");
    auto text = make_line_box({.x = 40, .y = 40, .width = 320, .height = 120, .font_size = 20}, "Hi");
    text.box.fill.color = "#0000ff";
    text.box.line.color = "#ff0000";
    text.box.line.width = 4;
    frame.text = text;

    const auto render = [&frame] {
        seventhslide::render::ElementRasterCache rasters;
        return render_scene_frame_image(frame, 400, 200, Qt::black, {.rasters = &rasters});
    };
    const QImage painted = render();
    // Inside the box, off the words: the fill. On the edge: the line, its
    // outer half included. Outside: nothing.
    CHECK(qBlue(painted.pixel(60, 140)) > 200);
    CHECK(qRed(painted.pixel(200, 40)) > 200);
    CHECK(qRed(painted.pixel(200, 38)) > 200);
    CHECK(qRed(painted.pixel(200, 30)) < 30);
    CHECK(qBlue(painted.pixel(200, 30)) < 30);

    // A fill of kind none paints only the line.
    frame.text->box.fill.kind = seventhslide::canvas::FillKind::None;
    const QImage lined = render();
    CHECK(qBlue(lined.pixel(60, 140)) < 30);
    CHECK(qRed(lined.pixel(200, 40)) > 200);

    // With margins the frame is the element's rectangle: 20 px out from the
    // words' box on the left.
    frame.text->box.fill.kind = seventhslide::canvas::FillKind::Solid;
    frame.text->box.line.color.clear();
    frame.text->box.margins.left = 20;
    const QImage framed = render();
    CHECK(qBlue(framed.pixel(25, 100)) > 200);
    CHECK(qBlue(framed.pixel(15, 100)) < 30);
}

TEST_CASE("paint_text_content raises bible verse superscript spans", "[render][bible][verse]")
{
    auto paint = [](int rise_pct) {
        SceneTextContent content;
        content.box = {.width = 400, .height = 120, .align = "left", .valign = "bottom"};
        const TextSpan verse{"3:16", {.size_pct = 50, .baseline_rise_pct = rise_pct, .margin_right_pct = 40}};
        content.lines = {SceneTextLine{.runs = {verse, TextSpan{"AAAA", {}}}}};
        return paint_onto_black([&](QPainter& p) { paint_text_content(p, content); }, {400, 120});
    };

    const QImage baseline = paint(0);
    const QImage raised = paint(40);
    // Raised verse ink should sit higher (smaller y) than baseline-aligned.
    REQUIRE(ink_centroid(raised).y() < ink_centroid(baseline).y() - 2.0);
}

TEST_CASE("Title boxes raise superscript spans", "[render][freeform][super]")
{
    auto paint = [](int rise_pct) {
        OverlayBox box{{0, 0, 400, 120}, {.text_align = "left", .vertical_align = "bottom"}};
        const TextSpan verse{"3:16", {.size_pct = 50, .baseline_rise_pct = rise_pct}};
        box.lines = {RichLine{verse, TextSpan{"AAAA", {}}}};
        return paint_onto_black([&](QPainter& p) { paint_overlay_box(p, box); }, {400, 120});
    };

    const QImage baseline = paint(0);
    const QImage raised = paint(40);
    REQUIRE(ink_centroid(raised).y() < ink_centroid(baseline).y() - 2.0);
}

TEST_CASE("Title boxes wrap long lines to their width", "[render][title]")
{
    OverlayBox box{{10, 10, 120, 160}, {.font_size = 28, .text_align = "left", .vertical_align = "top"}};
    // Wider than one line at 28px in a 120px box - must wrap (word + break-word).
    box.lines = {RichLine{TextSpan{"Amazing Grace How Sweet the Sound That Saved", {}}}};
    const QImage img = paint_onto_black([&](QPainter& p) { paint_overlay_box(p, box); }, {200, 200});

    REQUIRE(any_ink_in(img, 10, 10, 130, 170));
    REQUIRE_FALSE(any_ink_outside(img, 10, 10, 130, 170));

    // Expect ink on more than one vertical band (wrapped rows).
    int ink_rows = 0;
    for (int y = 10; y < 170; ++y) {
        ink_rows += any_ink_in(img, 10, y, 130, y + 1) ? 1 : 0;
    }
    REQUIRE(ink_rows > 40);
}

TEST_CASE("a frame's body paints, and a blank frame's does not", "[render]")
{
    auto frame = plain_frame(SceneMode::Song, 400, 300, "#000000");
    frame.text = make_line_box({.width = 400, .height = 300}, "Live");

    SECTION("normal frame paints ink")
    {
        const QImage img = render_scene_frame_image(frame, 400, 300);
        REQUIRE(count_ink(img) > 50);
    }

    SECTION("blank suppresses text")
    {
        frame.is_blank = true;
        const QImage img = render_scene_frame_image(frame, 400, 300);
        REQUIRE(count_ink(img) == 0);
    }
}

TEST_CASE("a body span rgb() paints that color, not the box color", "[render][color]")
{
    auto text = sample_text("Liberation Sans", 64, false, "M", 200, 80);
    text.box.color = "#0000ff";
    text.lines[0].runs[0].style.color = "rgb(255, 0, 0)";
    const QImage img = paint_onto_black([&](QPainter& p) { paint_text_content(p, text); }, {200, 80});

    REQUIRE(count_pixels(img, [](QRgb px) { return qRed(px) > 200 && qGreen(px) < 40 && qBlue(px) < 40; }) > 0);
    REQUIRE(count_pixels(img, [](QRgb px) { return qBlue(px) > 200 && qRed(px) < 40 && qGreen(px) < 40; }) == 0);
}

// A themed reference box is a text object on the frame, so it paints with the
// object stack - the same code a Freeform text box goes through.
TEST_CASE("a themed text element paints in its box", "[render]")
{
    auto frame = plain_frame(SceneMode::Bible, 400, 300, "#000000");

    OverlayBox box{{10, 220, 380, 70}, {.font_size = 28, .text_align = "left"}};
    box.lines = {RichLine{TextSpan{"John 3:16", {}}}, RichLine{TextSpan{"KJV", {}}}};
    frame.objects.push_back({.id = "te_bible_ref", .text = std::move(box)});

    const QImage img = render_scene_frame_image(frame, 400, 300);

    REQUIRE(any_ink_in(img, 10, 220, 390, 290));
    REQUIRE_FALSE(any_ink_in(img, 0, 0, 400, 200));
}

TEST_CASE("a clock object paints in its place", "[render]")
{
    const auto frame = clock_frame(28);

    // Every clock is an object: it paints with the z-ordered stack, at its own
    // slot, whether it came from a Freeform deck or a text theme.
    const QDateTime when(QDate(2026, 7, 30), QTime(14, 5, 9));
    const QImage img = render_scene_frame_image(frame, 400, 300, Qt::black, {.now = when});

    REQUIRE(any_ink_in(img, 10, 10, 120, 50));
    REQUIRE_FALSE(any_ink_in(img, 200, 200, 390, 290));
}

namespace {

/// Timers that read the same whatever clock asks.
class OneReading final : public seventhslide::scene::ClockTimers {
public:
    explicit OneReading(std::optional<seventhslide::scene::ClockReading> reading) : reading_(std::move(reading)) {}
    [[nodiscard]] std::optional<seventhslide::scene::ClockReading>
    read_clock(const seventhslide::canvas::ClockTimer& /*timer*/, std::int64_t /*now_ms*/) const override
    {
        return reading_;
    }

private:
    std::optional<seventhslide::scene::ClockReading> reading_;
};

/// A frame with one clock that follows a timer, on a box of its own color.
[[nodiscard]] SceneFrame timer_frame(std::shared_ptr<const seventhslide::scene::ClockTimers> timers)
{
    auto frame = clock_frame(40);
    auto& clock = *frame.objects[0].object;
    clock.w = 200;
    clock.h = 60;
    clock.fill.color = "#202020";
    clock.clock_mode = seventhslide::canvas::ClockMode::Timer;
    clock.clock_timer.over_color = "#ff0000";
    frame.clock_timers = std::move(timers);
    return frame;
}

}  // namespace

TEST_CASE("A clock paints its timer, in overtime in a color of its own", "[render][timers]")
{
    const auto paint = [](std::optional<ClockReading> reading) {
        return render_scene_frame_image(timer_frame(std::make_shared<OneReading>(std::move(reading))), 400, 300);
    };
    const auto has = [](const QImage& img, QRgb color) {
        return count_pixels(img, [color](QRgb px) { return (px & 0xffffffU) == (color & 0xffffffU); }) > 0;
    };
    const auto normal = paint(ClockReading{.text = "1:00"});
    REQUIRE(has(normal, qRgb(0x20, 0x20, 0x20)));
    CHECK(has(normal, qRgb(255, 255, 255)));
    CHECK(paint(ClockReading{.text = "2:47"}) != normal);

    const auto over = paint(ClockReading{.text = "-0:45", .over = true});
    CHECK(has(over, qRgb(255, 0, 0)));
    CHECK_FALSE(has(over, qRgb(255, 255, 255)));

    // Gone, its box with it.
    CHECK_FALSE(has(paint(std::nullopt), qRgb(0x20, 0x20, 0x20)));

    // A design has no timers: a sample to place.
    CHECK(render_scene_frame_image(timer_frame(nullptr), 400, 300)
          == paint(ClockReading{.text = std::string(seventhslide::scene::k_sample_timer_text)}));
}

TEST_CASE("The next change of a frame's clocks is the soonest of them", "[render][timers]")
{
    using seventhslide::render::next_clock_change_ms;
    const QDateTime now(QDate(2026, 12, 20), QTime(10, 0, 0, 400));
    CHECK_FALSE(next_clock_change_ms(SceneFrame{}, now));

    const auto running = std::make_shared<OneReading>(ClockReading{.text = "1:00", .changes_in_ms = 250});
    auto frame = timer_frame(running);
    CHECK(next_clock_change_ms(frame, now) == 250);
    // One standing still, or gone, is looked at each second.
    frame.clock_timers = std::make_shared<OneReading>(ClockReading{.text = "1:00"});
    CHECK(next_clock_change_ms(frame, now) == 1000);
    frame.clock_timers = std::make_shared<OneReading>(std::nullopt);
    CHECK(next_clock_change_ms(frame, now) == 1000);

    // With a time of day beside it, and under a stack above.
    auto time = frame.objects.front();
    time.object->clock_mode = seventhslide::canvas::ClockMode::WallClock;
    frame.objects.push_back(time);
    CHECK(next_clock_change_ms(frame, now) == 600);
    SceneFrame above;
    above.stacked_below.push_back(seventhslide::scene::share_frame(timer_frame(running)));
    above.stacked_below.push_back(seventhslide::scene::share_frame(std::move(frame)));
    CHECK(next_clock_change_ms(above, now) == 250);
}

TEST_CASE("clock objects honor bold, italic and underline", "[render]")
{
    const QDateTime when(QDate(2026, 7, 30), QTime(14, 5, 9));
    auto render = [&](bool bold, bool italic, bool underline) {
        auto frame = clock_frame(40);
        frame.objects[0].object->bold = bold;
        frame.objects[0].object->italic = italic;
        frame.objects[0].object->underline = underline;
        return render_scene_frame_image(frame, 400, 300, Qt::black, {.now = when});
    };

    const QImage plain = render(false, false, false);
    const QImage bold = render(true, false, false);
    const QImage italic = render(false, true, false);
    const QImage underline = render(false, false, true);
    REQUIRE(count_ink(plain) > 0);
    // Bold is heavier and an underline is a bar more; italic is merely
    // different. Each must move the raster.
    REQUIRE(count_ink(bold) > count_ink(plain));
    REQUIRE(italic != plain);
    REQUIRE(count_ink(underline) > count_ink(plain));
}

TEST_CASE("inline bold is heavier than regular without ghosting", "[render][bold]")
{
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtFontFaces faces(fonts);

    auto paint_glyph = [&](bool bold) {
        auto text = sample_text("Liberation Sans", 110, false, "I", 400, 200);
        text.lines[0].runs[0].style.bold = bold;
        return paint_scaled(text, faces, 1.0, {400, 200}, QPainter::TextAntialiasing);
    };

    const QImage bold_img = paint_glyph(true);
    const QImage plain_img = paint_glyph(false);
    const int bold_ink = count_ink(bold_img);
    const int plain_ink = count_ink(plain_img);
    INFO("bold_ink=" << bold_ink << " plain_ink=" << plain_ink);
    REQUIRE(plain_ink > 0);
    REQUIRE(bold_ink > plain_ink);

    // Ghosting is a second draw shifted by ~4% em. Extra ink from a real
    // weight change is a thicker stem, not a copy of the regular glyph.
    const int offset = std::max(1, static_cast<int>(std::lround(110.0 * 0.04)));
    int extra = 0;
    int extra_explained_by_shift = 0;
    for (int y = 0; y < plain_img.height(); ++y) {
        for (int x = 0; x < plain_img.width(); ++x) {
            const bool bold_px = !near_black(bold_img.pixel(x, y), 8);
            const bool plain_px = !near_black(plain_img.pixel(x, y), 8);
            if (!bold_px || plain_px) {
                continue;
            }
            ++extra;
            const int sx = x - offset;
            if (sx >= 0 && !near_black(plain_img.pixel(sx, y), 8)) {
                ++extra_explained_by_shift;
            }
        }
    }
    INFO("extra=" << extra << " shift_overlap=" << extra_explained_by_shift);
    REQUIRE(extra > 0);
    REQUIRE(extra_explained_by_shift < extra * 0.75);
}

TEST_CASE("mixed-weight runs paint heavier than plain at Main size", "[render][bold]")
{
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtFontFaces faces(fonts);

    const auto plain = sample_text("EB Garamond", 110, false, "Early morning song", 1800, 200);
    auto mixed = plain;
    mixed.lines[0].runs = {TextSpan{"Early ", {}}, TextSpan{"morning", {.bold = true}}, TextSpan{" song", {}}};

    const int bold_ink = count_ink(paint_scaled(mixed, faces, 1.0, {1800, 200}, QPainter::TextAntialiasing));
    const int plain_ink = count_ink(paint_scaled(plain, faces, 1.0, {1800, 200}, QPainter::TextAntialiasing));
    INFO("bold_ink=" << bold_ink << " plain_ink=" << plain_ink);
    REQUIRE(bold_ink > plain_ink);
}

TEST_CASE("preview-scale glyphs keep design-size advance", "[render][preview]")
{
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtFontFaces faces(fonts);

    const auto content = sample_text(
        "Liberation Sans", 48, false,
        "1:27 He it is, who coming after me is preferred before me, whose sandal strap I am not worthy to loose.",
        1800, 120);

    const QImage full = paint_scaled(content, faces, 1.0, {1800, 120}, QPainter::TextAntialiasing);
    const int full_right = ink_box(full).right();
    REQUIRE(full_right > 400);

    const QImage preview = paint_scaled(content, faces, k_preview_scale, {320, 40}, QPainter::TextAntialiasing);
    const int preview_right = ink_box(preview).right();
    REQUIRE(preview_right > 0);

    const double preview_design_right = static_cast<double>(preview_right) / k_preview_scale;
    INFO("full_right=" << full_right << " preview_design_right=" << preview_design_right);
    // One preview pixel is ~6 design pixels. Integer snap without advance
    // matching overruns ~4% (tens of design pixels) and clips verses that
    // fill the theme box.
    REQUIRE(std::abs(preview_design_right - static_cast<double>(full_right))
            < std::max(12.0, 0.015 * static_cast<double>(full_right)));
}

TEST_CASE("faux bold keeps weight under preview-scale transforms", "[render][bold][preview]")
{
    seventhslide::fonts::FontRegistry fonts;
    seventhslide::test::use_fixture_fonts(fonts);
    seventhslide::layout::QtFontFaces faces(fonts);

    // A family with no Bold anywhere: bold is the faux thicken.
    const std::string family(seventhslide::test::k_fixture_plain);
    const auto probe = faces.resolve(
        seventhslide::layout::FontStyle{.family = family, .size_px = 110.0, .bold = true});
    REQUIRE(probe.needs_synthetic_embolden());

    auto ink_at_scale = [&](bool bold, double scale) {
        auto text = sample_text(family, 110, false, "Hamburg", 800, 200);
        text.lines[0].runs[0].style.bold = bold;
        return count_ink(paint_scaled(text, faces, scale, {400, 200}, QPainter::TextAntialiasing));
    };

    const int full_plain = ink_at_scale(false, 1.0);
    const int full_bold = ink_at_scale(true, 1.0);
    const int prev_plain = ink_at_scale(false, k_preview_scale);
    const int prev_bold = ink_at_scale(true, k_preview_scale);
    REQUIRE(full_plain > 0);
    REQUIRE(prev_plain > 0);
    const double full_ratio = static_cast<double>(full_bold) / static_cast<double>(full_plain);
    const double prev_ratio = static_cast<double>(prev_bold) / static_cast<double>(prev_plain);
    INFO("full_ratio=" << full_ratio << " prev_ratio=" << prev_ratio);
    REQUIRE(full_ratio > 1.0);
    REQUIRE(prev_ratio > 1.0);
    // Faux bold is a design-space thicken (~3% of the font size), so the
    // preview must gain about the share of ink the output screen gains: not a
    // halo, and not a stem that vanished because it fell below a device pixel.
    // Antialiasing at the small size gains it more (about 1.6 times as much,
    // in Qt 6.8 and 6.12), so the bounds are on the gain, apart.
    const double gain = (prev_ratio - 1.0) / (full_ratio - 1.0);
    INFO("the preview's gain over the full size's: " << gain);
    REQUIRE(gain > 0.8);
    REQUIRE(gain < 1.8);
}

TEST_CASE("preview-scale bold matches the downscaled output", "[render][bold][preview]")
{
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtFontFaces faces(fonts);

    // Families with a real bold file, and one whose bold has to be faked.
    for (const std::string& family : {std::string("Liberation Sans"), std::string("Open Sans"),
                                     std::string("EB Garamond"), std::string("Abril Fatface")}) {
        for (const int size : {36, 60, 110}) {
            const double ratio = preview_ink_ratio(
                sample_text(family, size, true, "Hamburgefonstiv 123 quick brown", 1900, 200), faces);
            INFO(family << " size=" << size << " ratio=" << ratio);
            // Double-emboldening ran ~1.3x; a dropped faux-bold ran ~0.67x.
            REQUIRE(ratio > 0.9);
            REQUIRE(ratio < 1.12);
        }
    }
}

TEST_CASE("bold weight does not change with rendered size", "[render][bold]")
{
    // Up to 64 device px Qt draws cached glyph rasters, and above it fills the
    // outlines: one size on each side.
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtFontFaces faces(fonts);

    auto density = [&](const std::string& family, int px) {
        const auto text = sample_text(family, px, true, "Hamburgefonstiv 123", px * 22, px * 3);
        return ink_mass(paint_scaled(text, faces, 1.0, {px * 22, px * 3})) / double(px) / double(px);
    };

    for (const std::string& family : {std::string("Liberation Sans"), std::string("Open Sans")}) {
        const double small = density(family, 18);
        const double large = density(family, 110);
        INFO(family << " small=" << small << " large=" << large);
        REQUIRE(large > 0.0);
        REQUIRE(std::abs(small - large) < 0.08 * large);
    }
}

TEST_CASE("preview weight matches the downscaled output for plain text", "[render][preview]")
{
    // A 20px copyright line lands on ~3 device pixels in the operator preview,
    // and a glyph raster that small is grid-fit and darkened by the font
    // engine: a CFF face like Nimbus Sans drawn so has over twice the ink of
    // the audience screen, and reads as bold.
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtFontFaces faces(fonts);

    for (const std::string& family : {std::string("Liberation Sans"), std::string("Open Sans")}) {
        for (const int size : {16, 20, 24, 40, 80}) {
            const double ratio = preview_ink_ratio(
                sample_text(family, size, false, "Words and Music by Someone (c) 1962 Sample Publishing", 1900, 200),
                faces);
            INFO(family << " size=" << size << " ratio=" << ratio);
            // Outlines carry no grid fitting, so the preview runs a little
            // light where the output screen's own hinting thickens a 16px stem
            // to a whole pixel. Bolder than the output is the bug.
            REQUIRE(ratio < 1.15);
            REQUIRE(ratio > 0.65);
        }
    }
}

TEST_CASE("preview-scale text keeps its underline", "[render][preview]")
{
    // Preview text is painted as glyph outlines, and outlines carry no
    // decorations - the underline has to be drawn beside them.
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtFontFaces faces(fonts);

    const auto plain = sample_text("Liberation Sans", 60, false, "Underlined", 1900, 200);
    auto underlined = plain;
    underlined.lines[0].runs[0].style.underline = true;

    const int plain_ink = count_ink(paint_scaled(plain, faces, k_preview_scale, {320, 60}));
    const int underlined_ink = count_ink(paint_scaled(underlined, faces, k_preview_scale, {320, 60}));
    REQUIRE(plain_ink > 0);
    REQUIRE(underlined_ink > plain_ink);
}

// A frame is measured once when it is built; paint draws it exactly as it
// would have measured it itself (a clock or a hand-built frame).
TEST_CASE("a measured frame paints exactly as paint would measure it", "[render][metrics]")
{
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtTextMeasurer measurer(fonts);
    const auto* faces = &measurer.faces();

    SceneTextContent text;
    text.box = {.x = 30, .y = 30, .width = 740, .height = 340, .font_size = 40};
    SceneTextLine styled;
    styled.runs = seventhslide::model::parse_inline_markup("Plain <b>bold</b> <i>it</i> <size=60>big</size>");
    SceneTextLine chords{.chords = parse_chord_line("[G]Amazing [D]grace")};
    text.lines = {styled, chords};

    OverlayBox box{{40, 40, 300, 300}, {.font_size = 36}};
    box.lines = {seventhslide::model::parse_inline_markup("A title long enough to wrap, with <b>bold</b>")};

    const QImage text_lazy = paint_onto_black([&](QPainter& p) { paint_text_content(p, text, {.faces = faces}); });
    const QImage box_lazy = paint_onto_black([&](QPainter& p) { paint_overlay_box(p, box, {.faces = faces}); });

    seventhslide::scene::measure_text_content(text, measurer);
    box.layout = seventhslide::layout::lay_out_overlay(box, measurer);
    REQUIRE(text.lines[0].metrics.has_value());
    REQUIRE(box.layout->rows.size() > 1);

    REQUIRE(count_ink(text_lazy) > 0);
    REQUIRE(paint_onto_black([&](QPainter& p) { paint_text_content(p, text, {.faces = faces}); }) == text_lazy);
    REQUIRE(paint_onto_black([&](QPainter& p) { paint_overlay_box(p, box, {.faces = faces}); }) == box_lazy);
}

// Paint takes a measured frame's word for where text goes: it does not measure
// again.
TEST_CASE("paint draws text where the frame's metrics put it", "[render][metrics]")
{
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtTextMeasurer measurer(fonts);
    const auto* faces = &measurer.faces();

    auto text = make_line_box({.width = 800, .height = 400, .font_size = 40, .align = "left"}, "Hello");
    seventhslide::scene::measure_text_content(text, measurer);
    const auto text_left = [&] {
        return ink_box(paint_onto_black([&](QPainter& p) { paint_text_content(p, text, {.faces = faces}); })).left();
    };
    const int at = text_left();
    text.lines[0].metrics->x[0] += 200.0;
    REQUIRE(text_left() - at == 200);

    OverlayBox box{{0, 0, 800, 400}, {.font_size = 40, .text_align = "left"}};
    box.lines = {seventhslide::model::parse_inline_markup("Hello")};
    box.layout = seventhslide::layout::lay_out_overlay(box, measurer);
    const auto box_left = [&] {
        return ink_box(paint_onto_black([&](QPainter& p) { paint_overlay_box(p, box, {.faces = faces}); })).left();
    };
    const int box_at = box_left();
    box.layout->rows[0].runs[0].x += 150.0;
    REQUIRE(box_left() - box_at == 150);
}

TEST_CASE("A still's clock shows the time it is given", "[render]")
{
    seventhslide::render::StillPaint still;
    still.frame = seventhslide::scene::share_frame(clock_frame(28));
    still.size = QSize(400, 300);
    const auto at = [&](QTime time) {
        still.now = QDateTime(QDate(2000, 1, 1), time);
        return seventhslide::render::paint_still(still);
    };
    CHECK(at(QTime(12, 0)) != at(QTime(9, 47)));
}

TEST_CASE("A line's type paints over the box's", "[render][lines]")
{
    SceneTextContent content;
    content.box = {.width = 400, .height = 200, .font_size = 40, .align = "left", .valign = "top"};
    content.lines = {
        SceneTextLine{.runs = {TextSpan{"Active", {}}}, .type = {.bold = true, .color = "#ff0000"}},
        SceneTextLine{.runs = {TextSpan{"Other", {}}}, .type = {.size = 20, .color = "#0000ff"}},
    };

    const QImage img = paint_onto_black([&](QPainter& p) { paint_text_content(p, content); }, {400, 200});

    CHECK(count_pixels(img, [](QRgb px) { return qRed(px) > 200 && qGreen(px) < 60 && qBlue(px) < 60; }) > 50);
    CHECK(count_pixels(img, [](QRgb px) { return qBlue(px) > 200 && qRed(px) < 60 && qGreen(px) < 60; }) > 20);
    CHECK(count_pixels(img, [](QRgb px) { return qRed(px) > 200 && qGreen(px) > 200 && qBlue(px) > 200; }) == 0);
}

TEST_CASE("A turned text box turns its words", "[render][text][rotation]")
{
    OverlayBox box{{150, 150, 100, 100}, {.font_size = 40, .text_align = "left", .vertical_align = "top"}};
    box.lines = {RichLine{TextSpan{"MM", {}}}};
    const auto paint = [&] {
        return paint_onto_black([&](QPainter& p) { paint_overlay_box(p, box); }, {400, 400});
    };
    const auto lit = [](const QImage& img, const QRect& area) {
        return seventhslide::test::count_pixels_in(img, area, [](QRgb px) { return qRed(px) > 128; });
    };
    // Level: along the box's top; none of it down the right side.
    const QImage level = paint();
    CHECK(lit(level, QRect(150, 150, 100, 50)) > 0);
    CHECK(lit(level, QRect(200, 205, 50, 45)) == 0);
    // A quarter turn clockwise: the top row is now down the right side.
    box.rotation = 90;
    const QImage turned = paint();
    CHECK(lit(turned, QRect(200, 150, 50, 100)) > 0);
    CHECK(lit(turned, QRect(150, 150, 45, 100)) == 0);
}

TEST_CASE("A turned body box turns its words and its frame, on the canvas", "[render][text][rotation]")
{
    // The lyrics' frame, 200x100 in the middle of the canvas, on red. Its words
    // are along its top, and with a wide margin on the right.
    auto frame = seventhslide::test::plain_frame(seventhslide::scene::SceneMode::Song, 400, 400, "#000000");
    SceneTextContent content;
    content.box = {.x = 100, .y = 150, .width = 140, .height = 100, .font_size = 30, .align = "left",
                   .valign = "top"};
    content.box.margins = {.left = 0, .top = 0, .right = 60, .bottom = 0};
    content.box.fill.color = "#ff0000";
    content.lines = {SceneTextLine{.runs = {TextSpan{"MMM", {}}}}};
    const auto paint = [&](double rotation, seventhslide::render::ElementRasterCache* rasters, QSize size) {
        content.box.rotation = rotation;
        frame.text = content;
        return seventhslide::render::render_scene_frame_image(frame, size.width(), size.height(), Qt::black,
                                                              {.rasters = rasters});
    };
    const auto words = [](const QImage& img, const QRect& area) {
        return seventhslide::test::count_pixels_in(img, area, [](QRgb px) { return qGreen(px) > 128; });
    };
    const auto red = [](QRgb px) { return qRed(px) > 200 && qGreen(px) < 60; };

    seventhslide::render::ElementRasterCache cache;
    for (auto* rasters : {static_cast<seventhslide::render::ElementRasterCache*>(nullptr), &cache, &cache}) {
        INFO((rasters != nullptr ? "cached" : "live"));
        const QImage level = paint(0, rasters, {400, 400});
        CHECK(red(level.pixel(110, 240)));
        CHECK(words(level, QRect(100, 150, 200, 50)) > 0);
        CHECK(words(level, QRect(100, 205, 200, 45)) == 0);

        // A quarter clockwise about the frame's middle it is 100 wide and 200
        // tall, its words down the right side, and nothing is where it lay.
        const QImage turned = paint(90, rasters, {400, 400});
        CHECK(red(turned.pixel(160, 103)));
        CHECK(red(turned.pixel(160, 296)));
        CHECK_FALSE(red(turned.pixel(160, 97)));
        CHECK_FALSE(red(turned.pixel(160, 303)));
        CHECK_FALSE(red(turned.pixel(110, 240)));
        CHECK(words(turned, QRect(200, 100, 50, 200)) > 0);
        CHECK(words(turned, QRect(150, 100, 45, 200)) == 0);
    }

    // Longer than the canvas is tall: it does not reach into the bars of a
    // screen of another shape.
    content.box.x = -100;
    content.box.width = 540;
    const QImage tall = paint(90, nullptr, {400, 500});
    CHECK(red(tall.pixel(160, 55)));
    CHECK_FALSE(red(tall.pixel(160, 45)));
    CHECK_FALSE(red(tall.pixel(160, 455)));
}

TEST_CASE("A box's words paint in its case, and its chords as written", "[render][case]")
{
    using seventhslide::canvas::TextCase;
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtTextMeasurer measurer(fonts);
    const auto* faces = &measurer.faces();

    // A title or Freeform box, laid out first as a built frame is.
    const auto overlay_image = [&](const char* text, TextCase text_case) {
        OverlayBox box{{20, 20, 300, 360}, {.font_size = 36, .text_case = text_case}};
        box.show_chords = true;
        box.lines = {seventhslide::model::parse_inline_markup(text)};
        box.layout = seventhslide::layout::lay_out_overlay(box, measurer);
        return paint_onto_black([&](QPainter& p) { paint_overlay_box(p, box, {.faces = faces}); });
    };
    const QImage cased = overlay_image("[Am]A mighty fortress is our God", TextCase::Upper);
    REQUIRE(count_ink(cased) > 0);
    CHECK(cased == overlay_image("[Am]A MIGHTY FORTRESS IS OUR GOD", TextCase::None));
    CHECK(cased != overlay_image("[Am]A mighty fortress is our God", TextCase::None));

    // A song's body box.
    const auto body_image = [&](const char* text, TextCase text_case) {
        SceneTextContent content;
        content.box = {.x = 30, .y = 30, .width = 740, .height = 340, .font_size = 40, .text_case = text_case};
        SceneTextLine chords{.chords = parse_chord_line(text)};
        content.lines = {chords};
        seventhslide::scene::measure_text_content(content, measurer);
        return paint_onto_black([&](QPainter& p) { paint_text_content(p, content, {.faces = faces}); });
    };
    const QImage body = body_image("[Am]A mighty [Dm]fortress", TextCase::Upper);
    REQUIRE(count_ink(body) > 0);
    CHECK(body == body_image("[Am]A MIGHTY [Dm]FORTRESS", TextCase::None));
    CHECK(body_image("[Am]A MIGHTY [Dm]FORTRESS", TextCase::Lower)
          == body_image("[Am]a mighty [Dm]fortress", TextCase::None));
}

namespace {

/// A box of ``words`` across the middle of an 800 x 400 canvas that scrolls
/// left at 100 px a second, laid out.
[[nodiscard]] OverlayBox ticker(const std::string& words,
                                seventhslide::layout::QtTextMeasurer& measurer)
{
    OverlayBox box{{100, 100, 600, 100}, {.font_size = 40}};
    box.id = "ticker";
    box.lines = {RichLine{TextSpan{words, {}}}};
    box.scroll = {.on = true, .speed = 100, .repeat = false};
    box.layout = seventhslide::layout::lay_out_overlay(box, measurer);
    return box;
}

}  // namespace

TEST_CASE("Words that scroll paint where they are, inside their box", "[render][scroll]")
{
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtTextMeasurer measurer(fonts);
    const auto box = ticker("Hello", measurer);
    const auto at = [&](std::optional<double> ms) {
        seventhslide::render::ScrollTimes times;
        if (ms) {
            times["ticker"] = *ms;
        }
        return paint_onto_black([&](QPainter& p) {
            paint_overlay_box(p, box, {.faces = &measurer.faces(), .scrolls = &times});
        });
    };
    CHECK(count_ink(at(0)) == 0);
    // Half way across: 300 px from the right edge.
    const QRect middle = ink_box(at(3000));
    CHECK(std::abs(middle.left() - 400) <= 6);
    CHECK(middle.top() > 100);
    CHECK(middle.bottom() < 200);
    CHECK(ink_box(at(3100)) == middle.translated(-10, 0));
    // On its way in and out it is cut off at the box's edges.
    CHECK(ink_box(at(300)).right() < 700);
    CHECK(ink_box(at(6050)).left() >= 100);
    CHECK(count_ink(at(9000)) == 0);
    // With no time for it, it stands in the box.
    CHECK(std::abs(ink_box(at(std::nullopt)).left() - 100) <= 6);

    // The same on a screen of two pixels to one, and in a box turned about.
    const seventhslide::render::ScrollTimes half_way{{"ticker", 3000.0}};
    QImage fine(1600, 800, QImage::Format_ARGB32_Premultiplied);
    fine.setDevicePixelRatio(2);
    fine.fill(Qt::black);
    QPainter painter(&fine);
    paint_overlay_box(painter, box, {.faces = &measurer.faces(), .scrolls = &half_way});
    painter.end();
    CHECK(std::abs(ink_box(fine).left() - 2 * middle.left()) <= 2);
    CHECK(std::abs(ink_box(fine).top() - 2 * middle.top()) <= 2);
    auto turned = box;
    turned.rotation = 180;
    const QRect over = ink_box(paint_onto_black([&](QPainter& p) {
        paint_overlay_box(p, turned, {.faces = &measurer.faces(), .scrolls = &half_way});
    }));
    CHECK(std::abs(over.right() - (800 - middle.left())) <= 2);
    CHECK(std::abs(over.bottom() - (300 - middle.top())) <= 2);
}

TEST_CASE("Lines that scroll up stay as far apart, each aligned as the box is", "[render][scroll]")
{
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtTextMeasurer measurer(fonts);
    auto box = ticker("H", measurer);
    box.y = 0;
    box.h = 400;
    box.text_align = "right";
    for (int i = 0; i < 4; ++i) {
        box.lines.push_back(box.lines.front());
    }
    box.scroll.direction = seventhslide::canvas::ScrollDirection::Up;
    box.layout = seventhslide::layout::lay_out_overlay(box, measurer);
    // Where the lines begin and end at a scale that puts none on whole pixels.
    const auto edges = [&](double ms) {
        const seventhslide::render::ScrollTimes times{{"ticker", ms}};
        const QImage shown = paint_onto_black([&](QPainter& p) {
            p.scale(0.67, 0.67);
            paint_overlay_box(p, box, {.faces = &measurer.faces(), .scrolls = &times});
        });
        const QRect ink = ink_box(shown);
        CHECK(std::abs(ink.right() - 700 * 0.67) <= 6);
        std::vector<int> out;
        bool inked = false;
        for (int y = ink.top(); y <= ink.bottom() + 1; ++y) {
            const bool now = y <= ink.bottom()
                             && count_ink(shown.copy(QRect(0, y, shown.width(), 1))) > 0;
            if (now != inked) {
                out.push_back(y - ink.top());
                inked = now;
            }
        }
        return out;
    };
    const auto first = edges(3600);
    REQUIRE(first.size() == 10);
    for (int ms = 3605; ms < 3680; ms += 5) {
        CAPTURE(ms);
        CHECK(edges(ms) == first);
    }
}

TEST_CASE("Words that scroll are drawn once and copied, the same as drawn each time",
          "[render][scroll][raster]")
{
    seventhslide::test::ShippedFonts fonts;
    seventhslide::layout::QtTextMeasurer measurer(fonts);
    std::string words;
    for (int i = 0; i < 60; ++i) {
        words += "happy" + std::to_string(i) + " ";
    }
    auto box = ticker(words, measurer);
    box.text_align = "center";
    box.effects.text_outline = {.color = "#ff0000", .width = 4};
    box.effects.text_shadow = {.on = true, .color = "#0000ff", .blur = 6, .distance = 8};
    seventhslide::render::ElementRasterCache rasters;
    const auto paint = [&](double ms, seventhslide::render::ElementRasterCache* cache) {
        const seventhslide::render::ScrollTimes times{{"ticker", ms}};
        return paint_onto_black([&](QPainter& p) {
            p.scale(0.7, 0.7);
            paint_overlay_box(p, box, {.faces = &measurer.faces(),
                                       .scrolls = &times,
                                       .rasters = cache});
        });
    };
    // The words fill the box, across a join of two pieces.
    const double join = 10.0 * (600 + box.layout->rows.at(1).x - 300);
    CHECK(seventhslide::test::largest_diff(paint(join, &rasters), paint(join, nullptr)) <= 2);
    CHECK(rasters.misses() == 2);
    for (const double ms : {join + 17, join + 33, join + 512}) {
        CAPTURE(ms);
        CHECK(seventhslide::test::largest_diff(paint(ms, &rasters), paint(ms, nullptr)) <= 2);
    }
    CHECK(rasters.misses() == 2);
}
