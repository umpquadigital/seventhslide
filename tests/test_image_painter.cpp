#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "pixel_compare.hpp"
#include "scene_frame_helpers.hpp"
#include "scene_object_helpers.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/geom/shape_path.hpp>
#include <seventhslide/layout/overlays.hpp>
#include <seventhslide/model/static_media.hpp>
#include <seventhslide/render/element_raster_cache.hpp>
#include <seventhslide/render/image_painter.hpp>
#include <seventhslide/render/media_painter.hpp>
#include <seventhslide/render/object_fit.hpp>
#include <seventhslide/render/scene_compositor.hpp>
#include <seventhslide/render/text_painter.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QColor>
#include <QImage>
#include <QPainter>
#include <QRectF>

#include <cmath>
#include <cstdlib>
#include <filesystem>

using seventhslide::canvas::ObjectType;
using seventhslide::model::static_media_url;
using seventhslide::render::BackgroundImageCache;
using seventhslide::render::media_area_rect;
using seventhslide::render::object_fit;
using seventhslide::render::paint_image_media;
using seventhslide::render::render_scene_frame_image;
using seventhslide::scene::SceneFrame;
using seventhslide::scene::SceneImageMedia;
using seventhslide::scene::SceneMode;
using seventhslide::scene::SceneObject;

using seventhslide::test::nearly_rgb;
using seventhslide::test::placed;
using seventhslide::test::plain_frame;
using seventhslide::test::solid_image;

namespace {

/// What a still paints with: ``cache`` and nothing else.
seventhslide::render::SceneResources with_cache(BackgroundImageCache& cache)
{
    seventhslide::render::SceneResources res;
    res.cache = &cache;
    return res;
}

seventhslide::canvas::Object shape_box(double x, double y, double w, double h, const char* fill)
{
    auto sh = placed(ObjectType::Shape, x, y, w, h);
    sh.fill.color = fill;
    return sh;
}

/// Opaque ``left`` and ``right``, half and half.
QImage halves(QSize size, const QColor& left, const QColor& right)
{
    QImage picture = solid_image(size, left);
    QPainter p(&picture);
    p.fillRect(size.width() / 2, 0, size.width() / 2, size.height(), right);
    p.end();
    return picture;
}

/// A folder holding one picture, "/static/images/``name``", and a cache of it.
struct OnePicture {
    const seventhslide::test::TempDir root;
    BackgroundImageCache cache;

    OnePicture(const char* name, const QImage& picture)
    {
        const auto images = root.path / "images";
        std::filesystem::create_directories(images);
        REQUIRE(picture.save(QString::fromStdString((images / name).string())));
        cache.set_static_root(root.path);
    }
};

seventhslide::canvas::Object image_box(double x, double y, double w, double h, const char* file)
{
    auto img = placed(ObjectType::Image, x, y, w, h);
    img.filename = file;
    img.object_fit = "fill";
    return img;
}

/// A red shape and blue words on the same patch of canvas.
SceneFrame shape_and_text(int shape_z, int text_z)
{
    auto frame = plain_frame(SceneMode::Freeform, 200, 100, "#000000");

    seventhslide::layout::OverlayBox box{{0, 0, 200, 100},
                                         {.font_family = "Liberation Sans",
                                          .font_size = 60,
                                          .font_color = "#0000ff",
                                          .text_align = "center",
                                          .vertical_align = "middle"}};
    box.id = "text";
    box.lines.push_back({seventhslide::model::TextSpan{"HELLO", {}}});

    SceneObject shape{.z = shape_z, .id = "shape", .object = shape_box(0, 0, 200, 100, "#ff0000")};
    SceneObject text{.z = text_z, .id = "text", .text = std::move(box)};
    frame.objects = {std::move(shape), std::move(text)};
    return frame;
}

int blue_pixels(const QImage& img)
{
    return seventhslide::test::count_pixels(img, [](QRgb px) { return qBlue(px) > 120 && qRed(px) < 120; });
}

} // namespace

TEST_CASE("static_media_url builds /static paths", "[model]")
{
    REQUIRE(static_media_url("images", "a.png") == std::string("/static/images/a.png"));
    REQUIRE(static_media_url("images", "dir/a.png") == std::string("/static/images/a.png"));
    REQUIRE_FALSE(static_media_url("images", "").has_value());
    REQUIRE_FALSE(static_media_url("images", "..").has_value());
    // Stored names may use either separator.
    REQUIRE(static_media_url("images", "C:\\media\\b.png") == std::string("/static/images/b.png"));
    REQUIRE_FALSE(static_media_url("images", "dir/").has_value());
}

TEST_CASE("object_fit contain / cover / fill", "[render]")
{
    SECTION("contain letterboxes wide image")
    {
        // 200x100 into 100x100 -> scale 0.5 -> dest 100x50 centered y=25
        const auto p = object_fit("contain", 200, 100, QRectF(0, 0, 100, 100));
        REQUIRE(p.target.width() == Catch::Approx(100.0));
        REQUIRE(p.target.height() == Catch::Approx(50.0));
        REQUIRE(p.target.x() == Catch::Approx(0.0));
        REQUIRE(p.target.y() == Catch::Approx(25.0));
        REQUIRE(p.source.width() == Catch::Approx(200.0));
    }

    SECTION("cover crops wide image")
    {
        const auto p = object_fit("cover", 200, 100, QRectF(10.5, 20, 100, 100));
        REQUIRE(p.target.x() == Catch::Approx(10.5));
        REQUIRE(p.target.y() == Catch::Approx(20.0));
        REQUIRE(p.target.width() == Catch::Approx(100.0));
        REQUIRE(p.target.height() == Catch::Approx(100.0));
        REQUIRE(p.source.width() == Catch::Approx(100.0));
        REQUIRE(p.source.x() == Catch::Approx(50.0));
    }

    SECTION("fill stretches")
    {
        const auto p = object_fit("fill", 50, 25, QRectF(0, 0, 100, 100));
        REQUIRE(p.source.width() == Catch::Approx(50.0));
        REQUIRE(p.target.width() == Catch::Approx(100.0));
        REQUIRE(p.target.height() == Catch::Approx(100.0));
    }
}

TEST_CASE("paint_image_media contain into area", "[render]")
{
    OnePicture file("red.png", solid_image({40, 20}, QColor(255, 0, 0)));

    auto frame = plain_frame(SceneMode::Image, 200, 100, "#000000");
    frame.image = SceneImageMedia{
        .url = "/static/images/red.png",
        .index = 0,
        .count = 1,
        .area = {.enabled = true, .x = 0, .y = 0, .width = 100, .height = 100},
        .fit = "contain"};

    // Green underneath must not show through the letterbox.
    QImage out = solid_image({200, 100}, QColor(0, 255, 0));
    QPainter p(&out);
    paint_image_media(p, frame, {.cache = &file.cache});
    p.end();

    // contain into 100x100: dest is 100x50 at y=25 - center of area should be red
    REQUIRE(nearly_rgb(out.pixel(50, 50), 255, 0, 0));
    // Letterbox bands inside area are black (not green underlay / theme bleed)
    REQUIRE(nearly_rgb(out.pixel(50, 10), 0, 0, 0));
    REQUIRE(nearly_rgb(out.pixel(50, 90), 0, 0, 0));
    // Outside area stays green (plate is clipped to image area)
    REQUIRE(nearly_rgb(out.pixel(150, 50), 0, 255, 0));

    SECTION("disabled skips paint")
    {
        frame.image->area.enabled = false;
        out.fill(Qt::black);
        QPainter p2(&out);
        paint_image_media(p2, frame, {.cache = &file.cache});
        p2.end();
        REQUIRE(nearly_rgb(out.pixel(50, 50), 0, 0, 0));
    }
}

TEST_CASE("A text box's fill and line paint behind its words, where the words are",
          "[render][freeform][fill][line]")
{
    // A text object with a frame: the scene carries the object for the frame
    // and the laid-out box for the words.
    auto text = placed(ObjectType::Text, 20, 20, 160, 60);
    text.fill.color = "#0000ff";
    text.line.color = "#ff0000";
    text.line.width = 4;

    seventhslide::layout::OverlayBox words;
    static_cast<seventhslide::canvas::BoxRect&>(words) = text;
    static_cast<seventhslide::canvas::BoxType&>(words) = text;
    words.font_size = 12;
    words.font_color = "#ffffff";
    words.lines.push_back({seventhslide::model::TextSpan{"Hi", {}}});

    auto frame = plain_frame(SceneMode::Freeform, 200, 100, "#000000");
    SceneObject so{.id = "t1", .text = words, .object = text};
    frame.objects = {so};

    const auto render = [&frame] {
        seventhslide::render::ElementRasterCache rasters;
        seventhslide::render::SceneResources res;
        res.rasters = &rasters;
        return render_scene_frame_image(frame, 200, 100, Qt::black, res);
    };

    const QImage painted = render();
    // Inside the box, away from the words: the fill. On its top edge: the line.
    REQUIRE(nearly_rgb(painted.pixel(30, 70), 0, 0, 255));
    REQUIRE(nearly_rgb(painted.pixel(100, 20), 255, 0, 0));
    // Outside the box: nothing.
    REQUIRE(nearly_rgb(painted.pixel(10, 10), 0, 0, 0));

    // The frame turns with the object, about its middle: a quarter turn
    // stands it on end.
    frame.objects[0].object->rotation = 90;
    const QImage turned = render();
    REQUIRE(nearly_rgb(turned.pixel(30, 70), 0, 0, 0));
    REQUIRE(nearly_rgb(turned.pixel(100, 85), 0, 0, 255));

    // Without a frame the words paint over nothing.
    frame.objects[0].object.reset();
    const QImage bare = render();
    REQUIRE(nearly_rgb(bare.pixel(30, 70), 0, 0, 0));
}

TEST_CASE("A picture is cropped, recoloured and made see-through as it is placed",
          "[render][freeform][picture]")
{
    OnePicture file("halves.png", halves({40, 20}, QColor(255, 0, 0), QColor(0, 255, 0)));

    auto frame = plain_frame(SceneMode::Freeform, 200, 100, "#000000");
    const SceneObject picture{.id = "p", .object = image_box(20, 20, 80, 40, "halves.png")};
    frame.objects = {picture};
    const auto render = [&] {
        return render_scene_frame_image(frame, 200, 100, Qt::black, with_cache(file.cache));
    };

    const QImage whole = render();
    REQUIRE(nearly_rgb(whole.pixel(40, 40), 255, 0, 0));
    REQUIRE(nearly_rgb(whole.pixel(80, 40), 0, 255, 0));

    // The left half cropped off: the whole box is the green half.
    frame.objects[0].object->picture.crop.left = 0.5;
    const QImage cropped = render();
    REQUIRE(nearly_rgb(cropped.pixel(40, 40), 0, 255, 0));
    REQUIRE(nearly_rgb(cropped.pixel(80, 40), 0, 255, 0));
    frame.objects[0].object->picture.crop.left = 0;

    // Grayscale: the red is a grey; a tint: that grey in the tint's colour.
    frame.objects[0].object->picture.recolor = seventhslide::canvas::Recolor::Grayscale;
    const QRgb grey = render().pixel(40, 40);
    CHECK(std::abs(qRed(grey) - qGreen(grey)) <= 2);
    CHECK(std::abs(qRed(grey) - qBlue(grey)) <= 2);
    CHECK(qRed(grey) > 40);
    frame.objects[0].object->picture.recolor = seventhslide::canvas::Recolor::Tint;
    frame.objects[0].object->picture.tint = "#0000ff";
    const QRgb tinted = render().pixel(40, 40);
    CHECK(qBlue(tinted) > 40);
    CHECK(qRed(tinted) < 10);
    // Another tint of the picture is not the one before.
    frame.objects[0].object->picture.tint = "#ff0000";
    const QRgb reddened = render().pixel(40, 40);
    CHECK(qRed(reddened) > 40);
    CHECK(qBlue(reddened) < 10);
    frame.objects[0].object->picture.recolor = seventhslide::canvas::Recolor::None;

    // Half transparent over black: half as bright.
    frame.objects[0].object->picture.transparency = 0.5;
    const QRgb dim = render().pixel(40, 40);
    CHECK(qRed(dim) > 100);
    CHECK(qRed(dim) < 160);
    CHECK(qGreen(dim) < 10);
}

TEST_CASE("A picture fill is fitted and clipped to the shape", "[render][freeform][picture][fill]")
{
    // Red at its left end, which covering the box leaves out.
    QImage picture = solid_image({80, 20}, QColor(0, 0, 255));
    QPainter(&picture).fillRect(0, 0, 16, 20, Qt::red);
    OnePicture file("blue.png", picture);

    auto frame = plain_frame(SceneMode::Freeform, 200, 100, "#000000");
    SceneObject ellipse;
    ellipse.id = "e";
    ellipse.object = shape_box(20, 10, 160, 80, "#ff0000");
    ellipse.object->shape_kind = seventhslide::geom::ShapeKind::Ellipse;
    ellipse.object->line.color.clear();
    ellipse.object->fill.kind = seventhslide::canvas::FillKind::Picture;
    ellipse.object->fill.picture.file = "blue.png";
    ellipse.object->fill.picture.fit = "cover";
    frame.objects = {ellipse};

    const QImage painted = render_scene_frame_image(frame, 200, 100, Qt::black, with_cache(file.cache));
    // The centre is the picture, not the colour; the box's corner, outside
    // the ellipse, is untouched.
    REQUIRE(nearly_rgb(painted.pixel(100, 50), 0, 0, 255));
    REQUIRE(nearly_rgb(painted.pixel(30, 50), 0, 0, 255));
    REQUIRE(nearly_rgb(painted.pixel(24, 14), 0, 0, 0));

    // A text box's frame takes a picture fill the same way.
    SceneObject text;
    text.id = "t";
    text.object = *ellipse.object;
    text.object->type = seventhslide::canvas::ObjectType::Text;
    frame.objects = {text};
    const QImage framed = render_scene_frame_image(frame, 200, 100, Qt::black, with_cache(file.cache));
    REQUIRE(nearly_rgb(framed.pixel(24, 14), 0, 0, 255));
}

TEST_CASE("Freeform text and shapes stack by z, not by kind", "[render][freeform][zorder]")
{
    // Whichever has the higher z wins, a shape or a text box.
    const QImage text_on_top = render_scene_frame_image(shape_and_text(0, 1), 200, 100);
    const QImage shape_on_top = render_scene_frame_image(shape_and_text(1, 0), 200, 100);

    REQUIRE(blue_pixels(text_on_top) > 0);
    REQUIRE(blue_pixels(shape_on_top) == 0);
    REQUIRE(nearly_rgb(shape_on_top.pixel(100, 50), 255, 0, 0));
}

TEST_CASE("A media area covers the canvas on an axis whose size is not positive", "[render]")
{
    const auto area_as = [](SceneFrame& shown, SceneMode mode) {
        shown.mode = mode;
        return media_area_rect(shown);
    };
    SceneFrame frame{.canvas_width = 1280, .canvas_height = 720};
    // No media at all: no area.
    CHECK(area_as(frame, SceneMode::Image) == QRectF());
    CHECK(area_as(frame, SceneMode::Video) == QRectF());

    frame.image = SceneImageMedia{
        .area = {.enabled = true, .x = 10, .y = 20, .width = -5, .height = 30}};
    CHECK(area_as(frame, SceneMode::Image) == QRectF(10, 20, 1280, 30));
    frame.image->area.width = 0;
    frame.image->area.height = 0;
    CHECK(area_as(frame, SceneMode::Image) == QRectF(10, 20, 1280, 720));
    frame.image->area = {.enabled = true, .width = 640, .height = -1};
    CHECK(area_as(frame, SceneMode::Image) == QRectF(0, 0, 640, 720));
}

TEST_CASE("A rotated or flipped object paints about its own centre, live or cached",
          "[render][freeform]")
{
    OnePicture file("halves.png", halves({20, 20}, QColor(0, 0, 255), QColor(0, 255, 0)));

    auto frame = plain_frame(SceneMode::Freeform, 200, 100);
    // An 80x20 bar turned a quarter about its centre (100, 50): 20 wide, 80 tall.
    SceneObject bar;
    bar.object = shape_box(60, 40, 80, 20, "#ff0000");
    bar.object->rotation = 90;
    // The halves image, mirrored: green now on the left.
    SceneObject photo;
    photo.z = 1;
    photo.object = image_box(150, 30, 40, 40, "halves.png");
    photo.object->flip_h = true;
    frame.objects = {bar, photo};

    seventhslide::render::ElementRasterCache rasters;
    for (auto* r : {static_cast<seventhslide::render::ElementRasterCache*>(nullptr), &rasters, &rasters}) {
        INFO((r ? "cached" : "live"));
        auto res = with_cache(file.cache);
        res.rasters = r;
        const QImage out = render_scene_frame_image(frame, 200, 100, Qt::black, res);
        CHECK(nearly_rgb(out.pixel(100, 15), 255, 0, 0));   // the turned bar's top
        CHECK(nearly_rgb(out.pixel(100, 85), 255, 0, 0));   // and bottom
        CHECK(nearly_rgb(out.pixel(65, 50), 0, 0, 0));      // where the bar lay before turning
        CHECK(nearly_rgb(out.pixel(155, 50), 0, 255, 0));   // mirrored: green left
        CHECK(nearly_rgb(out.pixel(185, 50), 0, 0, 255));   // blue right
    }
}

TEST_CASE("A wipe uncovers its share from the side it comes from", "[render][image_painter]")
{
    using enum seventhslide::model::TransitionDirection;
    const QRectF whole(10, 20, 100, 40);
    const auto part = [&whole](seventhslide::model::TransitionDirection from) {
        return seventhslide::render::wiped_part(whole, from, 0.25);
    };
    CHECK(part(Left) == QRectF(10, 20, 25, 40));
    CHECK(part(Right) == QRectF(85, 20, 25, 40));
    CHECK(part(Up) == QRectF(10, 20, 100, 10));
    CHECK(part(Down) == QRectF(10, 50, 100, 10));
}
