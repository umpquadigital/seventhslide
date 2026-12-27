#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "file_test_helpers.hpp"
#include "pixel_compare.hpp"
#include "scene_frame_helpers.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/render/background_painter.hpp>
#include <seventhslide/render/object_fit.hpp>
#include <seventhslide/render/static_assets.hpp>
#include <seventhslide/render/scene_compositor.hpp>
#include <seventhslide/render/text_painter.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QBuffer>
#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QPainter>

#include <cmath>
#include <filesystem>

using seventhslide::render::BackgroundImageCache;
using seventhslide::render::PaintContext;
using seventhslide::render::background_hides_stacks;
using seventhslide::render::fit_canvas;
using seventhslide::render::object_fit;
using seventhslide::render::paint_background;
using seventhslide::render::read_scaled;
using seventhslide::render::render_scene_frame_image;
using seventhslide::render::resolve_static_asset;
using seventhslide::render::safe_static_url;
using seventhslide::scene::SceneBackground;
using seventhslide::scene::SceneFrame;
using seventhslide::scene::SceneMode;

using seventhslide::test::nearly_rgb;
using seventhslide::test::plain_frame;
using seventhslide::test::save_picture;
using seventhslide::test::solid_image;
using seventhslide::test::write_file;

namespace {

/// A red canvas of 320x180, for a stack below.
SceneFrame lower_red()
{
    return plain_frame(SceneMode::Image, 320, 180, "#ff0000");
}

/// A square ``size`` wide filled with ``under``, with ``bg`` painted over all
/// of it.
QImage painted(const SceneBackground& bg, int size, const QColor& under, const PaintContext& ctx = {},
               const QImage* video_frame = nullptr)
{
    QImage out = solid_image({size, size}, under);
    QPainter p(&out);
    paint_background(p, bg, QRectF(0, 0, size, size), ctx, video_frame);
    p.end();
    return out;
}

}  // namespace

TEST_CASE("object_fit cover matches CSS background-size:cover crop", "[render]")
{
    SECTION("wider image crops horizontally")
    {
        // 200x100 into 100x100 -> scale=1, src 100x100 centered at x=50
        const auto c = object_fit("cover", 200, 100, QRectF(0, 0, 100, 100)).source;
        REQUIRE(c.width() == Catch::Approx(100.0));
        REQUIRE(c.height() == Catch::Approx(100.0));
        REQUIRE(c.x() == Catch::Approx(50.0));
        REQUIRE(c.y() == Catch::Approx(0.0));
    }

    SECTION("taller image crops vertically")
    {
        const auto c = object_fit("cover", 100, 200, QRectF(0, 0, 100, 100)).source;
        REQUIRE(c.width() == Catch::Approx(100.0));
        REQUIRE(c.height() == Catch::Approx(100.0));
        REQUIRE(c.x() == Catch::Approx(0.0));
        REQUIRE(c.y() == Catch::Approx(50.0));
    }

    SECTION("zero dims → empty")
    {
        const auto c = object_fit("cover", 0, 10, QRectF(0, 0, 100, 100)).source;
        REQUIRE(c.width() == Catch::Approx(0.0));
    }

    SECTION("a fractional destination keeps its own aspect")
    {
        // A freeform or media box need not land on whole pixels. The crop
        // must have the box's exact aspect, or the image is drawn stretched.
        const double dest_w = 100.9;
        const double dest_h = 50.0;
        const auto c = object_fit("cover", 1000, 1000, QRectF(0, 0, dest_w, dest_h)).source;
        REQUIRE(c.width() / c.height() == Catch::Approx(dest_w / dest_h).epsilon(1e-12));
        REQUIRE(c.x() == Catch::Approx(0.0));
        REQUIRE(c.y() == Catch::Approx((1000 - c.height()) * 0.5));
    }

    SECTION("a destination under one pixel still crops")
    {
        const auto c = object_fit("cover", 200, 100, QRectF(0, 0, 0.5, 0.5)).source;
        REQUIRE(c.width() == Catch::Approx(100.0));
        REQUIRE(c.height() == Catch::Approx(100.0));
    }
}

TEST_CASE("safe_static_url rejects unsafe paths", "[render]")
{
    REQUIRE(safe_static_url("/static/theme_backgrounds/a.png")
            == std::string("/static/theme_backgrounds/a.png"));
    // Spaces / parentheses are common in imported video filenames.
    REQUIRE(safe_static_url("/static/videos/My Clip (1).webm")
            == std::string("/static/videos/My Clip (1).webm"));
    REQUIRE_FALSE(safe_static_url("https://evil.example/x.png").has_value());
    REQUIRE_FALSE(safe_static_url("/static/../etc/passwd").has_value());
    REQUIRE_FALSE(safe_static_url("/static/foo\"bar.png").has_value());
    REQUIRE_FALSE(safe_static_url("/media/bg.jpg").has_value());
}

TEST_CASE("paint_background color / transparent / image", "[render]")
{
    SECTION("transparent leaves dest untouched")
    {
        const SceneBackground bg{.type = seventhslide::layout::BackgroundType::Transparent};
        REQUIRE(nearly_rgb(painted(bg, 40, QColor(0, 0, 40)).pixel(10, 10), 0, 0, 40, 8));
    }

    SECTION("named and functional colors paint, junk stays black")
    {
        const auto filled = [](const char* color) {
            return painted({.type = seventhslide::layout::BackgroundType::Color, .color = color}, 20, Qt::white)
                .pixel(10, 10);
        };
        REQUIRE(filled("red") == qRgb(255, 0, 0));
        REQUIRE(filled("rgb(0, 128, 0)") == qRgb(0, 128, 0));
        REQUIRE(filled("#abc") == QColor(QStringLiteral("#abc")).rgb());
        REQUIRE(filled("not-a-color") == qRgb(0, 0, 0));
    }

    SECTION("image cover paints from the media folder")
    {
        const seventhslide::test::TempDir root;
        const auto dir = root.path / "theme_backgrounds";
        std::filesystem::create_directories(dir);

        QImage src = solid_image({100, 50}, QColor(0, 200, 0), QImage::Format_RGB32);
        // Blue on both outer quarters, which a centered crop into a square leaves out.
        for (int y = 0; y < 50; ++y) {
            for (int x = 0; x < 25; ++x) {
                src.setPixel(x, y, qRgb(0, 0, 220));
                src.setPixel(99 - x, y, qRgb(0, 0, 220));
            }
        }
        REQUIRE(src.save(QString::fromStdString((dir / "bg.png").string()), "PNG"));

        BackgroundImageCache cache;
        cache.set_static_root(root.path);
        REQUIRE_FALSE(cache.get("/static/theme_backgrounds/bg.png").isNull());

        const SceneBackground bg{.type = seventhslide::layout::BackgroundType::Image,
                                 .image = "/static/theme_backgrounds/bg.png"};
        const QImage dest = painted(bg, 50, Qt::black, {.cache = &cache});
        REQUIRE(nearly_rgb(dest.pixel(25, 25), 0, 200, 0, 20));
        REQUIRE(nearly_rgb(dest.pixel(2, 25), 0, 200, 0, 20));
        REQUIRE(nearly_rgb(dest.pixel(47, 25), 0, 200, 0, 20));
    }

    SECTION("a smaller edge shrinks oversized sources")
    {
        const seventhslide::test::TempDir root;
        const auto dir = root.path / "images";
        save_picture(dir / "big.png", {800, 600}, QColor(10, 20, 30));

        BackgroundImageCache cache;
        cache.set_static_root(root.path);
        cache.set_edge(200);
        const QImage loaded = cache.get("/static/images/big.png");
        REQUIRE_FALSE(loaded.isNull());
        CHECK(loaded.size() == QSize(200, 150));
        CHECK(loaded.format() == QImage::Format_ARGB32_Premultiplied);
    }

    SECTION("missing image stays transparent")
    {
        BackgroundImageCache cache;
        cache.set_static_root("/nonexistent/static/root");
        const SceneBackground bg{.type = seventhslide::layout::BackgroundType::Image,
                                 .image = "/static/theme_backgrounds/missing.png"};
        const QImage dest = painted(bg, 40, QColor(12, 12, 12), {.cache = &cache});
        REQUIRE(nearly_rgb(dest.pixel(5, 5), 12, 12, 12, 8));
    }

    SECTION("video uses cover frame; poster color without frame")
    {
        const SceneBackground bg{.type = seventhslide::layout::BackgroundType::Video, .color = "#004080",
                                 .video = "/static/theme_backgrounds/loop.mp4"};
        REQUIRE(nearly_rgb(painted(bg, 40, Qt::black).pixel(5, 5), 0, 64, 128, 8));

        QImage frame = solid_image({80, 40}, QColor(0, 180, 0), QImage::Format_RGB32);
        REQUIRE(nearly_rgb(painted(bg, 40, Qt::black, {}, &frame).pixel(20, 20), 0, 180, 0, 20));
    }
}

TEST_CASE("read_scaled fits a picture in the box asked for and never enlarges it", "[render]")
{
    const seventhslide::test::TempDir dir;
    const auto wide = dir.path / "wide.png";
    QImage picture = solid_image({300, 200}, Qt::blue, QImage::Format_RGB32);
    REQUIRE(picture.save(QString::fromStdString(wide.string()), "PNG"));

    CHECK(read_scaled(wide, QSize(150, 150)).size() == QSize(150, 100));
    CHECK(read_scaled(wide, QSize(300, 50)).size() == QSize(75, 50));
    CHECK(read_scaled(wide, QSize(300, 200)).size() == QSize(300, 200));
    CHECK(read_scaled(wide, QSize(4000, 4000)).size() == QSize(300, 200));
    CHECK(read_scaled(dir.path / "missing.png", QSize(150, 150)).isNull());

    // One whose file says it is to be turned comes back upright. The box is
    // held against it as stored.
    QByteArray jpeg;
    QBuffer buffer(&jpeg);
    REQUIRE(buffer.open(QIODevice::WriteOnly));
    REQUIRE(picture.save(&buffer, "JPEG"));
    // An Exif block that says only: a quarter turn to the right.
    jpeg.insert(2, QByteArray::fromHex("ffe10022457869660000"
                                       "4d4d002a00000008000101120003000000010006000000000000"));
    const auto turned = dir.path / "turned.jpg";
    write_file(turned, jpeg.toStdString());
    CHECK(read_scaled(turned, QSize(150, 150)).size() == QSize(100, 150));
    CHECK(read_scaled(turned, QSize(150, 50)).size() == QSize(50, 75));
}

TEST_CASE("blank keeps background; resolve_static_asset", "[render]")
{
    const seventhslide::test::TempDir root;
    save_picture(root.path / "images" / "t.png", {16, 16}, QColor(30, 30, 200));

    REQUIRE(resolve_static_asset("/static/images/t.png", root.path).has_value());
    REQUIRE_FALSE(resolve_static_asset("/static/../images/t.png", root.path).has_value());

    auto frame = plain_frame(SceneMode::Song, 64, 48, "#203040");
    frame.is_blank = true;

    const QImage out = render_scene_frame_image(frame, 64, 48);
    REQUIRE(nearly_rgb(out.pixel(32, 24), 0x20, 0x30, 0x40, 12));
}

TEST_CASE("transparency checkerboard alternates and composites", "[render]")
{
    using seventhslide::render::composite_on_transparency_checkerboard;
    using seventhslide::render::paint_transparency_checkerboard;
    using seventhslide::render::transparency_checkerboard_cell_px;

    REQUIRE(transparency_checkerboard_cell_px(160, 90) == 8);
    REQUIRE(transparency_checkerboard_cell_px(1920, 1080) == 24);

    QImage grid(32, 32, QImage::Format_ARGB32_Premultiplied);
    {
        QPainter p(&grid);
        paint_transparency_checkerboard(p, QRectF(0, 0, 32, 32), 8);
    }
    const QRgb a = grid.pixel(0, 0);
    const QRgb b = grid.pixel(8, 0);
    REQUIRE(a != b);
    REQUIRE(grid.pixel(0, 8) == b);
    REQUIRE(grid.pixel(8, 8) == a);

    QImage overlay = solid_image({32, 32}, Qt::transparent);
    {
        QPainter p(&overlay);
        p.fillRect(0, 0, 8, 8, QColor(255, 0, 0));
    }
    const QImage composed = composite_on_transparency_checkerboard(overlay);
    REQUIRE(nearly_rgb(composed.pixel(2, 2), 255, 0, 0, 4));
    REQUIRE(composed.pixel(16, 16) == grid.pixel(16, 16));
}

TEST_CASE("An exactly fitting background paints the pixels it paints alone", "[render]")
{
    // A frame image with structure, so a misplaced or rescaled draw would show.
    QImage video(160, 90, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < video.height(); ++y) {
        for (int x = 0; x < video.width(); ++x) {
            video.setPixel(x, y, qRgb((x * 7) % 256, (y * 13) % 256, (x * y) % 256));
        }
    }

    const auto alone = [](const SceneFrame& frame, const QImage* bg_video) {
        QImage img = solid_image({frame.canvas_width, frame.canvas_height}, Qt::black);
        QPainter painter(&img);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        paint_background(painter, frame.background,
                         QRectF(0, 0, frame.canvas_width, frame.canvas_height), {}, bg_video);
        painter.end();
        return img;
    };

    auto frame = plain_frame(SceneMode::Empty, 320, 180);
    const auto exact = fit_canvas(320, 180, 320, 180);

    SECTION("video frame")
    {
        frame.background.type = seventhslide::layout::BackgroundType::Video;
        REQUIRE(background_hides_stacks(frame.background, exact, &video));
        seventhslide::render::SceneResources res;
        res.background_video_frame = &video;
        const QImage once = render_scene_frame_image(frame, 320, 180, QColor(Qt::black), res);
        REQUIRE(once == alone(frame, &video));
    }

    SECTION("opaque colour")
    {
        frame.background.type = seventhslide::layout::BackgroundType::Color;
        frame.background.color = "#336699";
        REQUIRE(background_hides_stacks(frame.background, exact, nullptr));
        REQUIRE(render_scene_frame_image(frame, 320, 180) == alone(frame, nullptr));
    }

    SECTION("translucent colour, at its own strength")
    {
        frame.background.type = seventhslide::layout::BackgroundType::Color;
        frame.background.color = "#80336699";
        REQUIRE_FALSE(background_hides_stacks(frame.background, exact, nullptr));
        REQUIRE(render_scene_frame_image(frame, 320, 180) == alone(frame, nullptr));
    }

    SECTION("images and letterboxed canvases do not hide the stacks")
    {
        frame.background.type = seventhslide::layout::BackgroundType::Image;
        REQUIRE_FALSE(background_hides_stacks(frame.background, exact, nullptr));
        frame.background.type = seventhslide::layout::BackgroundType::Video;
        const auto letterboxed = fit_canvas(320, 180, 400, 180);
        REQUIRE_FALSE(background_hides_stacks(frame.background, letterboxed, &video));
    }
}

TEST_CASE("A still of a video background shows the file's picture until one plays", "[render]")
{
    const seventhslide::test::TempDir root;
    write_file(root.path / "theme_backgrounds" / "loop.mp4", "a video");
    BackgroundImageCache cache([](const std::filesystem::path& path, int) {
        return path.filename() == "loop.mp4" ? solid_image({80, 45}, QColor(0, 180, 0)) : QImage();
    });
    cache.set_static_root(root.path);

    auto frame = plain_frame(SceneMode::Image, 160, 90, "#004080");
    frame.background.type = seventhslide::layout::BackgroundType::Video;
    frame.background.video = "/static/theme_backgrounds/loop.mp4";
    seventhslide::render::StillPaint still;
    still.size = QSize(160, 90);
    still.cache = &cache;
    const auto middle = [&] {
        still.frame = seventhslide::scene::share_frame(SceneFrame(frame));
        return paint_still(still).pixel(80, 45);
    };
    CHECK(nearly_rgb(middle(), 0, 180, 0, 2));
    still.background_video_frame = solid_image({80, 45}, QColor(200, 0, 0));
    CHECK(nearly_rgb(middle(), 200, 0, 0, 2));

    // A file that is not here leaves its colour.
    still.background_video_frame = {};
    frame.background.video = "/static/theme_backgrounds/gone.mp4";
    CHECK(nearly_rgb(middle(), 0, 64, 128, 2));
}

TEST_CASE("Letterbox bars show a colour background and nothing else of it", "[render]")
{
    const seventhslide::test::TempDir root;
    save_picture(root.path / "images" / "bg.png", {160, 90}, QColor(0, 200, 0));
    BackgroundImageCache cache;
    cache.set_static_root(root.path);
    REQUIRE_FALSE(cache.get("/static/images/bg.png").isNull());

    // A 16:9 canvas in a taller viewport: 320x180 centred in 320x240, with
    // bars 30 high above and below.
    auto frame = plain_frame(SceneMode::Song, 320, 180);
    const QColor letterbox(255, 0, 255);
    const auto bars_are = [](const QImage& img, QRgb want) {
        for (const int y : {0, 15, 29, 210, 225, 239}) {
            for (const int x : {0, 160, 319}) {
                if (img.pixel(x, y) != want) {
                    return false;
                }
            }
        }
        return true;
    };
    seventhslide::render::SceneResources res;
    res.cache = &cache;

    SECTION("a picture stays on the canvas")
    {
        frame.background.type = seventhslide::layout::BackgroundType::Image;
        frame.background.image = "/static/images/bg.png";
        const QImage img = render_scene_frame_image(frame, 320, 240, letterbox, res);
        CHECK(bars_are(img, letterbox.rgb()));
        CHECK(nearly_rgb(img.pixel(160, 120), 0, 200, 0, 8));
    }

    SECTION("a video's frame stays on the canvas")
    {
        QImage video = solid_image({160, 90}, QColor(0, 0, 200), QImage::Format_RGB32);
        res.background_video_frame = &video;
        frame.background.type = seventhslide::layout::BackgroundType::Video;
        frame.background.color = "#000000";
        const QImage img = render_scene_frame_image(frame, 320, 240, letterbox, res);
        CHECK(bars_are(img, letterbox.rgb()));
        CHECK(nearly_rgb(img.pixel(160, 120), 0, 0, 200, 8));
    }

    SECTION("a colour fills the bars")
    {
        frame.background.type = seventhslide::layout::BackgroundType::Color;
        frame.background.color = "#336699";
        const QImage img = render_scene_frame_image(frame, 320, 240, letterbox, res);
        CHECK(bars_are(img, qRgb(0x33, 0x66, 0x99)));
        CHECK(img.pixel(160, 120) == qRgb(0x33, 0x66, 0x99));
    }

    SECTION("a colour fading to another is one colour, bars and canvas alike")
    {
        frame.background.type = seventhslide::layout::BackgroundType::Color;
        frame.background.color = "#ffffff";
        const SceneBackground from{.type = seventhslide::layout::BackgroundType::Color,
                                   .color = "#000000"};
        auto pres = seventhslide::render::ScenePresentation::still(frame);
        pres.background_outgoing = &from;
        pres.background_progress = 0.5;
        const QImage img =
            seventhslide::render::render_scene_presentation_image(pres, 320, 240, letterbox, res);
        CHECK(img.pixel(160, 10) == img.pixel(160, 120));
        CHECK(img.pixel(160, 120) != qRgb(0, 0, 0));
        CHECK(img.pixel(160, 120) != qRgb(255, 255, 255));
    }

    SECTION("a colour on the stack below shows in the bars around a picture")
    {
        frame.background.type = seventhslide::layout::BackgroundType::Image;
        frame.background.image = "/static/images/bg.png";
        frame.stacked_below.push_back(seventhslide::scene::share_frame(lower_red()));
        const QImage img = render_scene_frame_image(frame, 320, 240, letterbox, res);
        CHECK(bars_are(img, qRgb(255, 0, 0)));
        CHECK(nearly_rgb(img.pixel(160, 120), 0, 200, 0, 8));
    }
}

TEST_CASE("A no-op top background leaves the stacks underneath visible", "[render][stacks]")
{
    // Green is the unpainted letterbox. A culled stack leaves it behind, so a
    // red lower stack cannot pass by accident.
    const QColor letterbox(0, 255, 0);

    // The middle pixel of a frame with ``bg`` over a red one, which it hides
    // or not, in a window ``width`` wide.
    const auto over_red = [&](const SceneBackground& bg, bool hides, int width = 320,
                              SceneMode mode = SceneMode::Song) {
        REQUIRE(background_hides_stacks(bg, fit_canvas(320, 180, width, 180), nullptr) == hides);
        auto top = plain_frame(mode, 320, 180);
        top.background = bg;
        top.stacked_below.push_back(seventhslide::scene::share_frame(lower_red()));
        return render_scene_frame_image(top, width, 180, letterbox).pixel(width / 2, 90);
    };
    SceneBackground bg;

    SECTION("transparent on an exact fit shows the stack")
    {
        bg.type = seventhslide::layout::BackgroundType::Transparent;
        REQUIRE(over_red(bg, false) == qRgb(255, 0, 0));
    }

    SECTION("the same stack shows when the output is letterboxed")
    {
        bg.type = seventhslide::layout::BackgroundType::Transparent;
        REQUIRE(over_red(bg, false, 400) == qRgb(255, 0, 0));
    }

    SECTION("an opaque top fill still covers the stack")
    {
        bg.type = seventhslide::layout::BackgroundType::Color;
        bg.color = "#000000";
        REQUIRE(over_red(bg, true) == qRgb(0, 0, 0));
    }

    SECTION("a layered image whose background was cleared does not wipe the image under it")
    {
        // clear_media_wipe_if_layered does this to every image/video layer
        // above the bottom, so the upper frame will not paint over the stack.
        bg.type = seventhslide::layout::BackgroundType::Transparent;
        bg.color.clear();
        REQUIRE(over_red(bg, false, 320, SceneMode::Image) == qRgb(255, 0, 0));
    }

    SECTION("a video with no frame and no poster shows the stack")
    {
        bg.type = seventhslide::layout::BackgroundType::Video;
        bg.color.clear();
        REQUIRE(over_red(bg, false) == qRgb(255, 0, 0));
    }

    SECTION("a video with no frame and an opaque poster still covers the stack")
    {
        bg.type = seventhslide::layout::BackgroundType::Video;
        bg.color = "#0000ff";
        REQUIRE(over_red(bg, true) == qRgb(0, 0, 255));
    }
}
