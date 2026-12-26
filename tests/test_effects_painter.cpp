// Shadows, glows, soft edges, text outlines and text shadows: derived from
// the element's own pixels, in device pixels, so they look the same live,
// retained and on the stage.

#include <catch2/catch_test_macros.hpp>

#include "pixel_compare.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/canvas/parts.hpp>
#include <seventhslide/layout/overlays.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/render/background_painter.hpp>
#include <seventhslide/render/canvas_fit.hpp>
#include <seventhslide/render/effects_painter.hpp>
#include <seventhslide/render/element_raster_cache.hpp>
#include <seventhslide/render/picture_painter.hpp>
#include <seventhslide/render/scene_compositor.hpp>
#include <seventhslide/render/text_painter.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QColor>
#include <QImage>
#include <QPainter>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <optional>

using seventhslide::canvas::Effects;
using seventhslide::render::blurred_coverage;
using seventhslide::render::coverage_of;
using seventhslide::render::paint_with_effects;
using seventhslide::render::shrunk_to_show;
using seventhslide::render::tinted_coverage;

namespace {

/// A white square of ``side`` in the middle of a transparent ``size`` image.
QImage square(int size, int side)
{
    QImage img(size, size, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    const int at = (size - side) / 2;
    p.fillRect(at, at, side, side, Qt::white);
    return img;
}

/// A grey image's total.
std::uint64_t grey_sum(const QImage& img)
{
    std::uint64_t sum = 0;
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            sum += qGray(img.pixel(x, y));
        }
    }
    return sum;
}

int grey(const QImage& img, int x, int y) { return qGray(img.pixel(x, y)); }

/// Paint a white rectangle at (60, 60, 80, 80) on black, with ``effects``.
QImage painted(const Effects& effects, double turn = 0.0)
{
    QImage img(200, 200, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::black);
    QPainter p(&img);
    if (turn != 0.0) {
        p.translate(100, 100);
        p.rotate(turn);
        p.translate(-100, -100);
    }
    paint_with_effects(p, effects, QRectF(60, 60, 80, 80),
                       [](QPainter& q) { q.fillRect(QRectF(60, 60, 80, 80), Qt::white); });
    return img;
}

bool is_red(QRgb px) { return qRed(px) > 150 && qGreen(px) < 80 && qBlue(px) < 80; }
bool is_green(QRgb px) { return qGreen(px) > 100 && qRed(px) < 80 && qBlue(px) < 80; }
bool is_blue(QRgb px) { return qBlue(px) > 100 && qRed(px) < 80 && qGreen(px) < 80; }
bool is_black(QRgb px) { return qRed(px) < 20 && qGreen(px) < 20 && qBlue(px) < 20; }
bool is_white(QRgb px) { return qRed(px) > 235 && qGreen(px) > 235 && qBlue(px) > 235; }

}  // namespace

TEST_CASE("A blur spreads coverage past the edge and keeps the total", "[render][effects]")
{
    seventhslide::test::ensure_qt_application();
    const QImage src = coverage_of(square(80, 20));  // 30..50
    CHECK(src.format() == QImage::Format_Grayscale8);
    CHECK(grey(src, 40, 40) == 255);
    CHECK(grey(src, 10, 10) == 0);
    const QImage soft = blurred_coverage(src, 6);
    CHECK(grey(soft, 40, 40) > 200);
    // Just outside the square: some; far away: none.
    CHECK(grey(soft, 53, 40) > 0);
    CHECK(grey(soft, 53, 40) < 255);
    CHECK(grey(soft, 70, 40) == 0);
    const auto before = grey_sum(src);
    const auto after = grey_sum(soft);
    CHECK(after > before * 97 / 100);
    CHECK(after < before * 103 / 100);
    // Under half a pixel is no blur at all.
    CHECK(blurred_coverage(src, 0.2) == src);
}

namespace {

/// One box of half-width ``w`` along the rows of ``src``, or down its columns:
/// whole sums, divided and rounded.
QImage boxed(const QImage& src, int w, bool columns)
{
    QImage out(src.size(), QImage::Format_Grayscale8);
    const int span = 2 * w + 1;
    const int length = columns ? src.height() : src.width();
    const auto at = [&](int line, int i) {
        return columns ? src.constScanLine(i)[line] : src.constScanLine(line)[i];
    };
    for (int line = 0; line < (columns ? src.width() : src.height()); ++line) {
        int sum = 0;
        for (int i = 0; i < std::min(w, length); ++i) {
            sum += at(line, i);
        }
        for (int i = 0; i < length; ++i) {
            sum += i + w < length ? at(line, i + w) : 0;
            const auto mean = static_cast<uchar>((sum + span / 2) / span);
            (columns ? out.scanLine(i)[line] : out.scanLine(line)[i]) = mean;
            sum -= i >= w ? at(line, i - w) : 0;
        }
    }
    return out;
}

/// Noise of ``lowest`` and up in ``area``, and 0 round it.
QImage noise(QSize size, const QRect& area, std::uint32_t lowest)
{
    QImage out(size, QImage::Format_Grayscale8);
    out.fill(0);
    std::uint32_t seed = 1;
    for (int y = area.top(); y <= area.bottom(); ++y) {
        for (int x = area.left(); x <= area.right(); ++x) {
            seed = seed * 1664525U + 1013904223U;
            out.scanLine(y)[x] = static_cast<uchar>(lowest + (seed >> 16) % (256U - lowest));
        }
    }
    return out;
}

}  // namespace

TEST_CASE("A blur is three boxes of whole sums, each mean rounded", "[render][effects]")
{
    const auto check = [](const QImage& src, int w) {
        QImage want = src;
        for (int pass = 0; pass < 3; ++pass) {
            want = boxed(boxed(want, w, false), w, true);
        }
        INFO(src.width() << " x " << src.height() << ", half-width " << w);
        CHECK(blurred_coverage(src, w / 0.6) == want);
    };
    // Every half-width to past both sides.
    const QImage whole = noise(QSize(97, 61), QRect(0, 0, 97, 61), 0);
    for (int w = 1; w <= 100; ++w) {
        check(whole, w);
    }
    // Large sums: the middle of a bright picture keeps them through every box.
    const QImage bright = noise(QSize(601, 601), QRect(0, 0, 601, 601), 200);
    check(bright, 150);
    check(bright, 300);
    // Ink in part of the picture, in its middle and at two corners; and none.
    for (const QRect& area : {QRect(40, 25, 17, 3), QRect(0, 0, 5, 9), QRect(90, 60, 7, 1)}) {
        for (int w = 1; w <= 40; ++w) {
            check(noise(QSize(97, 61), area, 1), w);
        }
    }
    check(noise(QSize(97, 61), QRect(), 0), 5);
    // The device pixel ratio is kept, whatever part of the picture has ink.
    for (const QRect& area : {QRect(0, 0, 97, 61), QRect(40, 25, 17, 3), QRect()}) {
        QImage dense = noise(QSize(97, 61), area, 0);
        dense.setDevicePixelRatio(2.0);
        CHECK(blurred_coverage(dense, 5).devicePixelRatio() == 2.0);
    }
}

TEST_CASE("Tinted coverage is the shape in one colour", "[render][effects]")
{
    seventhslide::test::ensure_qt_application();
    const QImage body = square(80, 40);  // 20..60
    const QImage src = coverage_of(body);
    const QImage red = tinted_coverage(src, QColor(255, 0, 0, 128));
    const QRgb inside = red.pixel(40, 40);
    CHECK(qAlpha(inside) == 128);
    CHECK(qRed(inside) == 128);  // premultiplied
    CHECK(qGreen(inside) == 0);
    CHECK(qAlpha(red.pixel(5, 5)) == 0);
    // Lifted coverage: a faint edge becomes solid.
    const QImage lifted = tinted_coverage(blurred_coverage(src, 6), QColor(0, 255, 0), 2.5);
    CHECK(qAlpha(lifted.pixel(40, 40)) == 255);
}

TEST_CASE("A shadow falls at its angle on the slide, whatever the body's turn",
          "[render][effects][shadow]")
{
    seventhslide::test::ensure_qt_application();
    Effects fx;
    fx.shadow.on = true;
    fx.shadow.color = "#ff0000";
    fx.shadow.blur = 0;
    fx.shadow.distance = 20;
    fx.shadow.angle = 0;  // to the right

    const QImage right = painted(fx);
    CHECK(is_white(right.pixel(100, 100)));
    CHECK(is_red(right.pixel(150, 100)));
    CHECK(is_black(right.pixel(50, 100)));
    CHECK(is_black(right.pixel(100, 150)));

    fx.shadow.angle = 90;  // straight down
    const QImage down = painted(fx);
    CHECK(is_red(down.pixel(100, 150)));
    CHECK(is_black(down.pixel(150, 100)));

    // The body turned half round: its shadow still falls down the slide.
    const QImage turned = painted(fx, 180);
    CHECK(is_red(turned.pixel(100, 150)));
    CHECK(is_black(turned.pixel(100, 50)));

    // With no effect on, the body is drawn as it is.
    const QImage plain = painted(Effects{});
    CHECK(is_white(plain.pixel(100, 100)));
    CHECK(is_black(plain.pixel(150, 100)));
}

TEST_CASE("A glow surrounds the body and a soft edge fades it", "[render][effects][glow]")
{
    seventhslide::test::ensure_qt_application();
    Effects fx;
    fx.glow.on = true;
    fx.glow.color = "#00ff00";
    fx.glow.size = 10;
    const QImage glow = painted(fx);
    CHECK(is_white(glow.pixel(100, 100)));
    CHECK(is_green(glow.pixel(144, 100)));
    CHECK(is_green(glow.pixel(100, 56)));
    CHECK(is_black(glow.pixel(185, 100)));

    Effects soft;
    soft.soft_edge = 10;
    const QImage faded = painted(soft);
    CHECK(is_white(faded.pixel(100, 100)));
    CHECK(qRed(faded.pixel(62, 100)) < 128);
    CHECK(qRed(faded.pixel(62, 100)) < qRed(faded.pixel(70, 100)));
}

TEST_CASE("A text outline paints round the glyphs and a text shadow under them",
          "[render][effects][text]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::layout::OverlayBox box{{20, 20, 360, 160}, {.font_size = 100, .bold = true}};
    box.lines.push_back({seventhslide::model::TextSpan{"HI", {}}});

    const auto count = [&box](auto pred) {
        QImage img(400, 200, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::black);
        QPainter p(&img);
        seventhslide::render::paint_overlay_box(p, box);
        return seventhslide::test::count_pixels(img, pred);
    };

    CHECK(count(is_white) > 200);
    CHECK(count(is_red) == 0);
    CHECK(count(is_blue) == 0);

    box.effects.text_outline.color = "#ff0000";
    box.effects.text_outline.width = 6;
    CHECK(count(is_red) > 200);
    CHECK(count(is_white) > 200);

    box.effects.text_outline.width = 0;
    box.effects.text_shadow.on = true;
    box.effects.text_shadow.color = "#0000ff";
    box.effects.text_shadow.blur = 0;
    box.effects.text_shadow.distance = 12;
    box.effects.text_shadow.angle = 45;
    CHECK(count(is_blue) > 200);
    CHECK(count(is_red) == 0);
}

TEST_CASE("The effects' reach says how far past the box they paint", "[render][effects]")
{
    Effects fx;
    CHECK(seventhslide::canvas::effects_reach(fx) == 0.0);
    fx.shadow.on = true;
    fx.shadow.blur = 8;
    fx.shadow.distance = 6;
    CHECK(seventhslide::canvas::effects_reach(fx) == 22.0);
    fx.glow.on = true;
    fx.glow.size = 20;
    CHECK(seventhslide::canvas::effects_reach(fx) == 40.0);
    // A soft edge fades inward: no reach of its own.
    Effects soft;
    soft.soft_edge = 30;
    CHECK(seventhslide::canvas::effects_reach(soft) == 0.0);
}

TEST_CASE("A picture shrunk for a preview keeps its shape and never grows", "[render][picture]")
{
    QImage big(1920, 1080, QImage::Format_ARGB32_Premultiplied);
    big.fill(Qt::white);
    const QImage small = shrunk_to_show(big, 480, 200);
    CHECK(small.width() == 480);
    CHECK(small.height() == 270);
    CHECK(shrunk_to_show(big, 1600, 900).size() == big.size());
    CHECK(shrunk_to_show(big, 3840, 2160).size() == big.size());
    CHECK(shrunk_to_show(QImage(), 100, 100).isNull());
}

namespace {

namespace sc = seventhslide::scene;
using seventhslide::render::EffectsCache;
using seventhslide::render::EffectsLook;
using seventhslide::render::ScenePresentation;
using seventhslide::render::SceneResources;

/// A shadow, a glow and a soft edge.
Effects every_effect()
{
    Effects effects;
    effects.shadow.on = true;
    effects.shadow.blur = 10;
    effects.shadow.distance = 14;
    effects.glow.on = true;
    effects.glow.size = 12;
    effects.soft_edge = 8;
    return effects;
}

/// A slide with nothing on it but a video with ``effects``.
sc::SceneFrame video_slide(const Effects& effects)
{
    sc::SceneFrame frame;
    frame.mode = sc::SceneMode::Freeform;
    frame.background.type = seventhslide::layout::BackgroundType::Color;
    frame.background.color = "#305070";
    sc::SceneObject video;
    video.plays = true;
    video.object.emplace();
    video.object->type = seventhslide::canvas::ObjectType::Video;
    video.object->filename = "clip.mp4";
    video.object->object_fit = "contain";
    video.object->x = 500.5;
    video.object->y = 260.25;
    video.object->w = 800;
    video.object->h = 450;
    video.object->effects = effects;
    frame.objects.push_back(video);
    return frame;
}

/// The ``n``th picture of a video ``size`` big: opaque, no two alike.
QImage video_picture(int n, QSize size = QSize(320, 180))
{
    QImage img(size, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            img.setPixel(x, y, qRgb((x * 7 + n * 40) & 255, (y * 3) & 255, (x ^ (y + n)) & 255));
        }
    }
    return img;
}

/// ``pres`` at ``size`` (device pixels) and ``dpr``, its video object showing
/// ``picture``, with its effects kept in ``kept`` (null: made each time), in
/// ``clip`` when there is one.
QImage video_painted(const ScenePresentation& pres, const QImage& picture, EffectsCache* kept,
                     QSize size, double dpr = 1.0, std::optional<QRectF> clip = std::nullopt)
{
    seventhslide::render::SourceFrames sources;
    const auto url = seventhslide::canvas::object_media_url(*pres.current->objects.front().object);
    REQUIRE(url);
    sources[sc::video_object_key(*url)].image = picture;
    SceneResources res;
    res.source_frames = &sources;
    res.effects = kept;
    QImage target(size, QImage::Format_ARGB32_Premultiplied);
    target.setDevicePixelRatio(dpr);
    target.fill(Qt::black);
    QPainter painter(&target);
    if (clip) {
        painter.setClipRect(*clip);
    }
    const QSizeF logical = target.deviceIndependentSize();
    const auto fit = seventhslide::render::fit_canvas(1920, 1080, static_cast<int>(logical.width()),
                                                      static_cast<int>(logical.height()));
    seventhslide::render::paint_scene_presentation(painter, pres, fit,
                                                   QRectF(QPointF(0, 0), logical), res);
    painter.end();
    return target;
}

}  // namespace

TEST_CASE("A playing video's effects are made once, and pixel for pixel what each frame's would be",
          "[render][effects][video]")
{
    seventhslide::test::ensure_qt_application();
    auto slide = video_slide(every_effect());
    auto& video = *slide.objects.front().object;
    struct Look {
        double opacity;
        double turn;
        bool flip;
        QSize size;
        double dpr = 1.0;
        std::optional<QRectF> clip;
    };
    const Look looks[] = {
        {1.0, 0.0, false, {960, 540}, 1.0, {}},
        {0.73, 0.0, false, {960, 540}, 1.0, {}},
        {0.2, 0.0, false, {683, 384}, 1.0, {}},
        {1.0, 17.0, false, {683, 384}, 1.0, {}},
        {0.5, -31.0, true, {960, 540}, 1.0, {}},
        {1.0, 0.0, false, {500, 388}, 1.0, {}},
        {0.9, 5.0, false, {960, 540}, 2.0, {}},
        {0.6, 9.0, false, {960, 540}, 1.0, QRectF(300.5, 160.5, 220, 130)},
    };
    for (const auto& look : looks) {
        INFO("opacity " << look.opacity << ", turned " << look.turn << ", " << look.size.width()
                        << "x" << look.size.height() << " at " << look.dpr);
        video.opacity = look.opacity;
        video.rotation = look.turn;
        video.flip_h = look.flip;
        const auto pres = ScenePresentation::still(slide);
        EffectsCache kept;
        for (int n = 0; n < 3; ++n) {
            const QImage picture = video_picture(n);
            REQUIRE(video_painted(pres, picture, &kept, look.size, look.dpr, look.clip)
                    == video_painted(pres, picture, nullptr, look.size, look.dpr, look.clip));
        }
        CHECK(kept.misses() == 1);
        CHECK(kept.hits() == 2);
    }
}

TEST_CASE("A video's effects are made again when they, its box or its shape change",
          "[render][effects][video]")
{
    seventhslide::test::ensure_qt_application();
    auto slide = video_slide(every_effect());
    auto& video = *slide.objects.front().object;
    EffectsCache kept;
    QSize size(960, 540);
    QImage picture = video_picture(0);
    const auto made_again = [&] {
        const auto before = kept.misses();
        const auto pres = ScenePresentation::still(slide);
        REQUIRE(video_painted(pres, picture, &kept, size)
                == video_painted(pres, picture, nullptr, size));
        return kept.misses() - before;
    };
    CHECK(made_again() == 1);
    CHECK(made_again() == 0);
    video.effects.shadow.color = "#c0ff0000";
    CHECK(made_again() == 1);
    video.effects.glow.size = 20;
    CHECK(made_again() == 1);
    video.effects.soft_edge = 0;
    CHECK(made_again() == 1);
    video.w = 700;
    CHECK(made_again() == 1);
    size = QSize(683, 384);  // another destination's
    CHECK(made_again() == 1);
    picture = video_picture(1, QSize(200, 200));  // contained in its box otherwise
    CHECK(made_again() == 1);
    // The shadow falls elsewhere, and is the same shadow.
    video.effects.shadow.angle = 200;
    CHECK(made_again() == 0);
}

TEST_CASE("A video that moves, by its build or with its slide, keeps no effects",
          "[render][effects][video]")
{
    seventhslide::test::ensure_qt_application();
    using seventhslide::model::TransitionType;
    const auto from = video_slide({});
    auto to = video_slide(every_effect());
    const auto paint = [&](TransitionType type, EffectsCache& kept) {
        for (const double progress : {0.31, 0.47}) {
            ScenePresentation pres;
            pres.current = &to;
            pres.outgoing = &from;
            pres.content_type = type;
            pres.content_progress = progress;
            pres.elapsed_ms = 400.0 * progress;
            const QImage picture = video_picture(0);
            REQUIRE(video_painted(pres, picture, &kept, QSize(960, 540))
                    == video_painted(pres, picture, nullptr, QSize(960, 540)));
        }
    };
    const auto build = [&](seventhslide::canvas::AnimationEffect effect) {
        sc::SceneBuild one;
        one.effect = effect;
        one.duration_ms = 400;
        to.objects.front().builds.assign(1, one);
    };
    to.objects.front().id = "video";
    {
        build(seventhslide::canvas::AnimationEffect::FlyIn);
        EffectsCache kept;
        paint(TransitionType::Fade, kept);
        CHECK(kept.size() == 0);
    }
    build(seventhslide::canvas::AnimationEffect::Fade);
    for (const auto type : {TransitionType::Push, TransitionType::Zoom}) {
        EffectsCache kept;
        paint(type, kept);
        CHECK(kept.size() == 0);
    }
    // One that fades where it is keeps them.
    EffectsCache kept;
    paint(TransitionType::Fade, kept);
    CHECK(kept.misses() == 1);
    CHECK(kept.hits() == 1);
}

// A still slide is composited once and may then stand for an hour.
TEST_CASE("A slide with nothing drawn live keeps no effects of the one before",
          "[render][effects][video]")
{
    seventhslide::test::ensure_qt_application();
    const auto video = video_slide(every_effect());
    const auto still = video_slide({});
    const QImage picture = video_picture(0);
    EffectsCache kept;
    (void)video_painted(ScenePresentation::still(video), picture, &kept, QSize(960, 540));
    CHECK(kept.size() == 1);
    (void)video_painted(ScenePresentation::still(still), picture, &kept, QSize(960, 540));
    CHECK(kept.size() == 0);
    CHECK(kept.bytes() == 0);
}

TEST_CASE("Kept effects go once unused, and what is over their budget is not kept",
          "[render][effects]")
{
    seventhslide::test::ensure_qt_application();
    EffectsLook look;
    look.shadow = QColor(0, 0, 0, 128);
    look.shadow_blur = 4;
    const QImage small = coverage_of(square(64, 20));
    const QImage other = coverage_of(square(64, 30));

    EffectsCache kept;
    const QImage made = kept.effects_of(small, look).shadow;
    CHECK(made == tinted_coverage(blurred_coverage(small, 4), look.shadow));
    // The coverage, a byte a pixel, and the shadow, four.
    CHECK(kept.bytes() == 5u * 64u * 64u);
    for (std::uint64_t i = 0; i < EffectsCache::k_keep_passes; ++i) {
        kept.begin_pass();
    }
    CHECK(kept.size() == 1);
    kept.begin_pass();
    CHECK(kept.size() == 0);
    CHECK(kept.bytes() == 0);

    // One composite without any, finished, is enough.
    (void)kept.effects_of(small, look);
    kept.end_pass();
    CHECK(kept.size() == 1);
    kept.begin_pass();
    kept.end_pass();
    CHECK(kept.size() == 0);
    CHECK(kept.bytes() == 0);

    // Room for one: the second is made each time, and the first stays.
    EffectsCache tight(8u * 64u * 64u);
    for (int i = 0; i < 3; ++i) {
        tight.begin_pass();
        CHECK(tight.effects_of(small, look).shadow == made);
        tight.end_pass();
        // Another destination's composite, of a size that does not fit, leaves
        // the first's where they are.
        tight.begin_pass();
        CHECK(tight.effects_of(other, look).shadow
              == tinted_coverage(blurred_coverage(other, 4), look.shadow));
        tight.end_pass();
    }
    CHECK(tight.size() == 1);
    CHECK(tight.hits() == 2);
    CHECK(tight.misses() == 4);
    CHECK(tight.bytes() <= 8u * 64u * 64u);
}

TEST_CASE("A soft edge under half a pixel leaves a see-through body as it is",
          "[render][effects]")
{
    seventhslide::test::ensure_qt_application();
    Effects effects;
    effects.soft_edge = 0.45;
    EffectsCache kept;
    QImage target(40, 40, QImage::Format_ARGB32_Premultiplied);
    target.fill(Qt::black);
    QPainter p(&target);
    paint_with_effects(p, effects, QRectF(10, 10, 20, 20),
                       [](QPainter& q) {
                           q.fillRect(QRectF(10, 10, 20, 20), QColor(255, 255, 255, 128));
                       },
                       &kept);
    p.end();
    CHECK(grey(target, 20, 20) >= 127);
    CHECK(grey(target, 20, 20) <= 129);
}

namespace {

/// A slide of objects that fade one by one, each with effects: a turned star,
/// a photo, and words with a shadow of their own over a framed box. ``tag``
/// puts them elsewhere, so each changes.
sc::SceneFrame fading_slide(int tag)
{
    sc::SceneFrame frame;
    frame.mode = sc::SceneMode::Freeform;
    frame.background.type = seventhslide::layout::BackgroundType::Color;
    frame.background.color = "#305070";
    const auto add = [&](const char* id, seventhslide::canvas::ObjectType type) -> sc::SceneObject& {
        sc::SceneObject obj;
        obj.id = id;
        obj.z = static_cast<int>(frame.objects.size());
        obj.transition.type = seventhslide::model::TransitionType::Fade;
        obj.object.emplace();
        obj.object->type = type;
        obj.object->w = 420;
        obj.object->h = 300;
        obj.object->y = 300.25 + 20 * tag;
        obj.object->effects = every_effect();
        frame.objects.push_back(obj);
        return frame.objects.back();
    };
    auto& star = *add("star", seventhslide::canvas::ObjectType::Shape).object;
    star.x = 100;
    star.shape_kind = seventhslide::geom::ShapeKind::Star;
    star.rotation = 17;
    star.fill.color = "#80c81e3c";
    star.line.color = "#ffffff";
    star.line.width = 9;
    auto& photo = *add("photo", seventhslide::canvas::ObjectType::Image).object;
    photo.x = 700;
    photo.filename = "photo.png";
    auto& words = add("words", seventhslide::canvas::ObjectType::Text);
    words.object->x = 1300;
    words.object->fill.color = "#60000000";
    words.text.emplace();
    words.text->x = 1300;
    words.text->y = words.object->y;
    words.text->w = 420;
    words.text->h = 300;
    words.text->font_family = "Liberation Sans";
    words.text->font_size = 72;
    words.text->effects.text_shadow.on = true;
    words.text->lines.push_back(seventhslide::model::parse_inline_markup("A mighty fortress"));
    return frame;
}

}  // namespace

TEST_CASE("An object's effects are made once for its fade, pixel for pixel as each frame's would be",
          "[render][effects][transition]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir root;
    std::filesystem::create_directories(root.path / "images");
    REQUIRE(video_picture(3).save(
        QString::fromStdString((root.path / "images" / "photo.png").string())));
    seventhslide::render::BackgroundImageCache images;
    images.set_static_root(root.path);
    const auto from = fading_slide(0);
    const auto to = fading_slide(1);
    for (const QSize size : {QSize(960, 540), QSize(683, 384)}) {
        INFO(size.width() << "x" << size.height());
        EffectsCache kept;
        seventhslide::render::ElementRasterCache rasters;
        seventhslide::render::ElementRasterCache plain_rasters;
        const auto paint = [&](const ScenePresentation& pres, bool keep) {
            SceneResources res;
            res.cache = &images;
            res.rasters = keep ? &rasters : &plain_rasters;
            res.effects = keep ? &kept : nullptr;
            return seventhslide::render::render_scene_presentation_image(
                pres, size.width(), size.height(), QColor(Qt::black), res);
        };
        std::uint64_t made = 0;
        for (const double progress : {0.1, 0.35, 0.5, 0.8, 0.95}) {
            INFO("progress " << progress);
            ScenePresentation pres;
            pres.current = &to;
            pres.outgoing = &from;
            pres.content_type = seventhslide::model::TransitionType::Fade;
            pres.content_progress = progress;
            const auto hits = kept.hits();
            REQUIRE(paint(pres, true) == paint(pres, false));
            // The star, the photo, the box and its words, on each side: made
            // for the first frame, found for the rest.
            if (made == 0) {
                made = kept.misses();
                CHECK(made > 0);
            } else {
                CHECK(kept.misses() == made);
                CHECK(kept.hits() - hits == 8);
            }
        }
        // Settled, each is a raster with its effects in it.
        REQUIRE(paint(ScenePresentation::still(to), true) == paint(ScenePresentation::still(to), false));
        CHECK(kept.misses() == made);
        CHECK(kept.size() == 0);
    }
}
