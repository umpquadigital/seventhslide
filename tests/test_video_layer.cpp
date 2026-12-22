// A video drawn by the output's window itself, under the presenter's
// composite with a hole for it: when it can be, that the two together are the
// composite in one picture, and what is painted again.

#include <catch2/catch_test_macros.hpp>

#include "pixel_compare.hpp"
#include "scene_object_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_wait.hpp"

#include <seventhslide/render/output_window.hpp>
#include <seventhslide/render/presenter_view.hpp>
#include <seventhslide/render/scene_compositor.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QImage>
#include <QPainter>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <utility>

using seventhslide::layout::BackgroundType;
using seventhslide::render::PresentedLayers;
using seventhslide::render::PresenterView;
using seventhslide::render::ScenePresentation;
using seventhslide::render::ScenePresenter;
using seventhslide::render::SceneResources;
using seventhslide::render::SourceFrames;
using seventhslide::scene::SceneFrame;
using seventhslide::scene::SceneMode;
using seventhslide::scene::share_frame;
using seventhslide::test::wait_until;

namespace {

/// A picture with an edge at every pixel and a slope across it.
[[nodiscard]] QImage picture(int w, int h, int shade = 0)
{
    QImage out(w, h, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            out.setPixel(x, y, qRgb((x * 7 + shade) % 256, (y * 11) % 256, (x + y) % 2 * 200));
        }
    }
    return out;
}

[[nodiscard]] seventhslide::scene::SceneObject box(int x, int y, int w, int h, const std::string& color,
                                                   double opacity = 1.0)
{
    seventhslide::scene::SceneObject out;
    seventhslide::canvas::Object shape;
    shape.type = seventhslide::canvas::ObjectType::Shape;
    shape.x = x;
    shape.y = y;
    shape.w = w;
    shape.h = h;
    shape.opacity = opacity;
    shape.fill.kind = seventhslide::canvas::FillKind::Solid;
    shape.fill.color = color;
    out.object = shape;
    out.z = 10;
    return out;
}

/// Boxes, one see-through, over a background video.
[[nodiscard]] SceneFrame over_background(const std::string& key = "song")
{
    SceneFrame frame;
    frame.mode = SceneMode::Song;
    frame.stack_id = "top";
    frame.transition_key = key;
    frame.canvas_width = 320;
    frame.canvas_height = 180;
    frame.background.type = BackgroundType::Video;
    frame.background.video = "/static/videos/motion.mp4";
    frame.objects.push_back(box(40, 30, 90, 50, "#ffffff"));
    frame.objects.push_back(box(100, 60, 120, 70, "#c02040", 0.5));
    return frame;
}

/// A stack's own video, in an area of the canvas, a box over its corner.
[[nodiscard]] SceneFrame own_video(const std::string& source = "content 1")
{
    SceneFrame frame;
    frame.mode = SceneMode::Video;
    frame.stack_id = "top";
    frame.transition_key = source;
    frame.canvas_width = 320;
    frame.canvas_height = 180;
    frame.background.type = BackgroundType::Color;
    frame.background.color = "#205080";
    frame.video = seventhslide::scene::SceneVideoMedia{
        .source = source, .url = "/static/videos/clip.mp4", .area = {.x = 40, .y = 20, .width = 200, .height = 130}};
    frame.objects.push_back(box(20, 10, 60, 40, "#ffffff", 0.7));
    return frame;
}

/// What a window draws of ``layers``, on whole pixels.
[[nodiscard]] QImage together(const PresentedLayers& layers)
{
    QImage out(layers.image.size(), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::black);
    QPainter painter(&out);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    if (!layers.video.isNull()) {
        painter.drawImage(layers.target, layers.video, layers.source);
    }
    painter.drawImage(0, 0, layers.image);
    return out;
}

[[nodiscard]] int largest_diff(const QImage& a, const QImage& b)
{
    if (a.size() != b.size()) {
        return 256;
    }
    int most = 0;
    for (int y = 0; y < a.height(); ++y) {
        for (int x = 0; x < a.width(); ++x) {
            const QRgb p = a.pixel(x, y);
            const QRgb q = b.pixel(x, y);
            most = std::max({most, std::abs(qRed(p) - qRed(q)), std::abs(qGreen(p) - qGreen(q)),
                             std::abs(qBlue(p) - qBlue(q))});
        }
    }
    return most;
}

/// A presenter asked for layers at one size, as a window asks.
struct Asked {
    ScenePresenter presenter;
    QSize size{640, 360};
    std::shared_ptr<seventhslide::render::PresenterSeat> seat = presenter.seat();
    QObject context;

    [[nodiscard]] PresentedLayers layers()
    {
        std::optional<PresentedLayers> got;
        presenter.request_layers(*seat, size, Qt::black, {}, true, &context,
                                 [&got](PresentedLayers shown) { got = std::move(shown); });
        REQUIRE(wait_until([&] { return got.has_value(); }));
        return std::move(*got);
    }
    void show(const QImage& image, double at = 0.0)
    {
        SourceFrames frames;
        frames["content 1"] = {image, seventhslide::render::SourceClock{at, 100.0}};
        presenter.set_source_frames(frames);
    }
};

[[nodiscard]] bool layered(const ScenePresentation& pres, const SceneResources& res, int w = 640, int h = 360)
{
    return seventhslide::render::video_layer_of(pres, w, h, res) != nullptr;
}

}  // namespace

TEST_CASE("A video is a layer when it is the one thing that moves", "[render][video_layer]")
{
    const QImage image = picture(160, 90);
    SourceFrames sources;
    sources["content 1"] = {image, {}};
    SceneResources res;
    res.background_video_frame = &image;
    res.source_frames = &sources;

    const SceneFrame song = over_background();
    const SceneFrame clip = own_video();
    CHECK(layered(ScenePresentation::still(song), res));
    CHECK(layered(ScenePresentation::still(clip), res));

    SECTION("not one with more pixels than the output")
    {
        CHECK(layered(ScenePresentation::still(song), res, 160, 90));
        CHECK_FALSE(layered(ScenePresentation::still(song), res, 159, 90));
    }
    SECTION("not a video with no picture yet, or nothing that moves")
    {
        SceneResources none;
        CHECK_FALSE(layered(ScenePresentation::still(song), none));
        CHECK_FALSE(layered(ScenePresentation::still(clip), none));
        SceneFrame still = song;
        still.background.type = BackgroundType::Color;
        CHECK_FALSE(layered(ScenePresentation::still(still), res));
    }
    SECTION("words may change over a background video, but not the background")
    {
        const SceneFrame before = over_background("before");
        ScenePresentation pres = ScenePresentation::still(song);
        pres.outgoing = &before;
        pres.content_progress = 0.5;
        CHECK(layered(pres, res));
        seventhslide::scene::SceneBackground color;
        color.type = BackgroundType::Color;
        pres.outgoing = nullptr;
        pres.background_outgoing = &color;
        CHECK_FALSE(layered(pres, res));
    }
    SECTION("not a stack's own video while its content changes")
    {
        const SceneFrame words = [] {
            SceneFrame f = over_background("words");
            f.background.type = BackgroundType::Color;
            return f;
        }();
        ScenePresentation pres = ScenePresentation::still(clip);
        pres.outgoing = &words;
        CHECK_FALSE(layered(pres, res));
    }
    SECTION("not two that move, though they are one source")
    {
        SceneFrame two = clip;
        two.background = song.background;
        CHECK_FALSE(layered(ScenePresentation::still(two), res));
        ScenePresentation same = ScenePresentation::still(clip);
        same.below.emplace_back().current = &clip;
        CHECK_FALSE(layered(same, res));
    }
    SECTION("a video under a stack of words")
    {
        SceneFrame words = song;
        words.background = {};
        ScenePresentation pres = ScenePresentation::still(words);
        CHECK_FALSE(layered(pres, res));
        pres.below.emplace_back().current = &clip;
        CHECK(layered(pres, res));
    }
}

TEST_CASE("The layers together are the composite in one picture", "[render][video_layer]")
{
    seventhslide::test::ensure_qt_application();
    Asked out;
    // Sizes and shapes whose hole is on whole pixels, which the painter here
    // needs; the window's test has the others.
    const auto same = [&](const char* what) {
        CAPTURE(what);
        const PresentedLayers layers = out.layers();
        REQUIRE_FALSE(layers.video.isNull());
        CHECK(largest_diff(together(layers), out.presenter.surface(out.size, Qt::black)) <= 2);
    };

    SECTION("a background video, letterboxed, over a stack whose colour fills the bars")
    {
        SceneFrame frame = over_background();
        SceneFrame below = over_background();
        below.stack_id = "below";
        below.background.type = BackgroundType::Color;
        below.background.color = "#30a050";
        frame.stacked_below.push_back(share_frame(below));
        out.presenter.present(share_frame(frame));
        out.presenter.set_background_video_frame(picture(160, 100));
        same("16:9");
        out.size = QSize(640, 480);
        same("bars above and below");
        out.size = QSize(960, 360);
        same("bars beside");
    }
    SECTION("a stack's own video, in its area")
    {
        out.presenter.present(share_frame(own_video()));
        out.show(picture(100, 65));
        same("the whole area");
        out.show(picture(65, 65));
        same("bars inside the area");
    }
    SECTION("words changing over a background video")
    {
        SceneFrame second = over_background("second");
        second.objects.front() = box(60, 70, 150, 60, "#20ff80", 0.8);
        out.presenter.present(share_frame(over_background()));
        out.presenter.set_background_video_frame(picture(160, 90));
        for (const auto type : {seventhslide::model::TransitionType::Fade, seventhslide::model::TransitionType::Push,
                                seventhslide::model::TransitionType::FadeThroughBlack}) {
            second.transition_key += "+";
            second.content_transition = {.type = type, .duration_ms = 60'000};
            out.presenter.present(share_frame(second));
            for (const double t : {0.25, 0.5, 0.75}) {
                out.presenter.set_fade_progress_for_test(t);
                same("mid-change");
            }
            out.presenter.settle();
        }
    }
}

TEST_CASE("A new picture of a video paints nothing else again", "[render][video_layer]")
{
    seventhslide::test::ensure_qt_application();
    Asked out;
    out.presenter.present(share_frame(own_video()));
    out.show(picture(100, 65));
    const PresentedLayers first = out.layers();
    const auto painted = out.presenter.composites_painted_for_test();

    SECTION("a new picture")
    {
        const QImage next = picture(100, 65, 90);
        out.show(next);
        const PresentedLayers layers = out.layers();
        CHECK(layers.image.cacheKey() == first.image.cacheKey());
        CHECK(layers.video.cacheKey() == next.cacheKey());
        CHECK(out.presenter.composites_painted_for_test() == painted);
    }
    SECTION("a picture of another shape has another hole")
    {
        out.show(picture(65, 65));
        CHECK(out.layers().target != first.target);
        CHECK(out.presenter.composites_painted_for_test() == painted + 1);
    }
    SECTION("a destination that needs one picture of that shape shares it")
    {
        const auto sink = out.presenter.seat();
        bool came = false;
        out.presenter.request(*sink, out.size, Qt::black, {}, &out.context, [&came](const QImage&) { came = true; });
        REQUIRE(wait_until([&] { return came; }));
        const auto before = out.presenter.composites_painted_for_test();
        CHECK(out.layers().video.isNull());
        CHECK(out.presenter.composites_painted_for_test() == before);
    }
    SECTION("the same words, with the time a clock over it reads now")
    {
        SceneFrame frame = own_video();
        auto clock = seventhslide::test::scene_clock();
        clock.clock_mode = seventhslide::canvas::ClockMode::Countdown;
        clock.w = 200;
        clock.h = 60;
        seventhslide::scene::SceneObject over;
        over.object = clock;
        over.z = 20;
        frame.objects.push_back(over);
        out.presenter.present(share_frame(frame));
        out.show(picture(100, 65), 10.2);
        const QImage before = together(out.layers());
        out.show(picture(100, 65), 14.7);
        const QImage after = together(out.layers());
        CHECK(largest_diff(before, after) > 100);
        CHECK(largest_diff(after, out.presenter.surface(out.size, Qt::black)) <= 2);
    }
}

TEST_CASE("A change over a video that comes during another starts from the picture as it stood",
          "[render][video_layer]")
{
    seventhslide::test::ensure_qt_application();
    Asked out;
    ScenePresenter whole;  // asked for one picture throughout
    const auto both = [&](auto&& act) {
        act(out.presenter);
        act(whole);
    };
    const QImage video = picture(160, 90);
    const auto present = [&](const char* key, const char* color, bool other_background) {
        SceneFrame frame = over_background(key);
        frame.objects.front() = box(60, 70, 150, 60, color);
        if (other_background) {
            frame.background.type = BackgroundType::Color;
            frame.background.color = "#203040";
        }
        frame.content_transition = {.type = seventhslide::model::TransitionType::Fade, .duration_ms = 60'000};
        frame.background_transition = frame.content_transition;
        both([&](ScenePresenter& p) { p.present(share_frame(frame)); });
    };
    const auto step = [&](double t) {
        both([&](ScenePresenter& p) { p.set_fade_progress_for_test(t); });
        const PresentedLayers layers = out.layers();
        CHECK(largest_diff(together(layers), whole.surface(out.size, Qt::black)) <= 2);
        return !layers.video.isNull();
    };
    both([&](ScenePresenter& p) { p.set_background_video_frame(video); });
    present("one", "#ffffff", false);
    CHECK(step(1.0));
    present("two", "#ff0000", false);
    CHECK(step(0.5));
    present("three", "#00ff00", false);
    CHECK(step(0.3));
    // To another background in the middle of that, and back.
    present("four", "#0000ff", true);
    CHECK_FALSE(step(0.4));
    CHECK_FALSE(step(1.0));
    present("five", "#ffff00", false);
    CHECK_FALSE(step(0.5));
    CHECK(step(1.0));
}

TEST_CASE("Words and the video under them are of one moment", "[render][video_layer]")
{
    seventhslide::test::ensure_qt_application();
    Asked out;
    out.presenter.present(share_frame(own_video()));
    out.show(picture(100, 65));
    const QImage first = out.presenter.surface(out.size, Qt::black);

    // Asked for, and another item's words and picture come before it does.
    std::optional<PresentedLayers> got;
    out.presenter.request_layers(*out.seat, out.size, Qt::black, {}, true, &out.context,
                                 [&got](PresentedLayers shown) { got = std::move(shown); });
    SceneFrame next = own_video();
    next.transition_key = "next";
    next.objects.push_back(box(150, 80, 60, 50, "#00ff00"));
    out.presenter.present(share_frame(next));
    out.show(picture(100, 65, 90));
    REQUIRE(wait_until([&] { return got.has_value(); }));
    CHECK(largest_diff(together(*got), first) <= 2);

    const QImage second = together(out.layers());
    CHECK(largest_diff(second, first) > 100);
    CHECK(largest_diff(second, out.presenter.surface(out.size, Qt::black)) <= 2);
}

namespace {

/// A window that draws a video itself, whatever draws the window.
struct Shown {
    ScenePresenter presenter;
    SourceFrames sources;
    QQuickWindow window;
    PresenterView* view = nullptr;

    Shown()
    {
        window.setColor(Qt::black);
        view = new PresenterView(window.contentItem(), seventhslide::render::PresenterSeat::Role::Destination);
        view->set_draws_video(true);
        view->set_presenter(&presenter);
        resize(641, 397);  // its hole falls between pixels
        window.show();
    }
    ~Shown() { view->set_presenter(nullptr); }
    Shown(const Shown&) = delete;
    Shown& operator=(const Shown&) = delete;

    void resize(int w, int h)
    {
        window.resize(w, h);
        view->setSize(QSizeF(w, h));
    }
    void play(const QImage& image)
    {
        sources["content 1"].image = image;
        presenter.set_source_frames(sources);
    }
    /// The window comes to show the composite in one picture.
    [[nodiscard]] bool shows_it()
    {
        return wait_until([&] {
            const QImage shown = window.grabWindow().convertToFormat(QImage::Format_RGB32);
            const QImage whole = presenter.surface(view->pixel_size(), Qt::black);
            return largest_diff(shown, whole.convertToFormat(QImage::Format_RGB32)) <= 4;
        });
    }
};

/// A slope, not an edge at each pixel: how a renderer scales is not what the
/// window's tests are about.
[[nodiscard]] QImage slope(int w, int h, int blue)
{
    QImage out(w, h, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            out.setPixel(x, y, qRgb(40 + x * 200 / w, 40 + y * 200 / h, blue));
        }
    }
    return out;
}

}  // namespace

TEST_CASE("A window that draws a video itself shows the composite in one picture",
          "[render][window][view][video_layer]")
{
    seventhslide::test::ensure_qt_application();
    Shown out;
    out.presenter.present(share_frame(own_video()));
    out.play(slope(100, 65, 40));
    CHECK(out.shows_it());
    out.play(slope(100, 65, 200));
    CHECK(out.shows_it());

    SECTION("to a background video, to a still, and back")
    {
        out.presenter.set_background_video_frame(slope(160, 90, 90));
        out.presenter.present(share_frame(over_background()));
        CHECK(out.shows_it());
        SceneFrame still = over_background("still");
        still.background.type = BackgroundType::Color;
        still.background.color = "#405060";
        out.presenter.present(share_frame(still));
        CHECK(out.shows_it());
        out.presenter.present(share_frame(over_background()));
        CHECK(out.shows_it());
    }
    SECTION("at another size while it plays")
    {
        out.resize(500, 281);
        out.play(slope(100, 65, 80));
        CHECK(out.shows_it());
    }
}

TEST_CASE("A window drawn smaller than it is has no line round a video it draws itself",
          "[render][window][view][video_layer]")
{
    seventhslide::test::ensure_qt_application();
    Shown out;
    out.view->set_max_height(150);
    out.resize(1000, 563);
    out.presenter.present(share_frame(own_video()));
    out.play(slope(100, 65, 200));
    REQUIRE(wait_until([&] { return out.window.isSceneGraphInitialized(); }));
    if (!QSGRendererInterface::isApiRhiBased(out.window.rendererInterface()->graphicsApi())) {
        SKIP("the software renderer draws nothing past a picture's edge");
    }
    // Across the middle of the canvas and down it: the blue background, the
    // video, and the background again.
    CHECK(wait_until([&] {
        const QImage shown = out.window.grabWindow();
        int least = 255;
        for (int x = 0; x < shown.width(); ++x) {
            least = std::min(least, qBlue(shown.pixel(x, shown.height() / 2)));
        }
        for (int y = 0; y < shown.height(); ++y) {
            least = std::min(least, qBlue(shown.pixel(shown.width() / 2, y)));
        }
        return shown.width() >= 1000 && least > 0x70;
    }));
}

TEST_CASE("A window that draws a video itself keeps its frame rate, and paints the words once",
          "[render][window][view][video_layer][frame-rate]")
{
    using seventhslide::render::frame_period;
    seventhslide::test::ensure_qt_application();
    Shown out;
    out.view->set_frame_rate(15);
    CHECK(out.presenter.grid() == frame_period(15));
    out.presenter.present(share_frame(own_video()));
    out.play(slope(100, 65, 0));
    REQUIRE(out.shows_it());

    // Four times as many pictures as it shows.
    int pictures = 0;
    std::atomic<int> shown{0};
    QObject::connect(&out.window, &QQuickWindow::frameSwapped, &out.window, [&shown] { ++shown; }, Qt::DirectConnection);
    QTimer source;
    source.setTimerType(Qt::PreciseTimer);
    source.setInterval(16);
    QObject::connect(&source, &QTimer::timeout, [&] { out.play(slope(100, 65, ++pictures)); });
    const auto painted = out.presenter.composites_painted_for_test();
    const auto start = std::chrono::steady_clock::now();
    source.start();
    REQUIRE(wait_until([&] { return pictures >= 40; }));
    source.stop();
    const auto beats = (std::chrono::steady_clock::now() - start) / frame_period(15);
    INFO("pictures " << pictures << ", shown " << shown << ", beats " << beats);
    CHECK(shown > 1);
    CHECK(shown <= beats + 3);
    // With its hole, after the check's own in one picture.
    CHECK(out.presenter.composites_painted_for_test() <= painted + 1);
}

TEST_CASE("An output window the CPU draws takes its video in the composite", "[render][window][video_layer]")
{
    seventhslide::test::ensure_qt_application();
    ScenePresenter presenter;
    presenter.present(share_frame(own_video()));
    seventhslide::render::OutputWindow window(QStringLiteral("out-main"), QStringLiteral("Main"), QRect(0, 0, 640, 360),
                                              QStringLiteral("window"));
    window.set_presenter(&presenter);
    window.show();
    REQUIRE(wait_until([&] { return window.isSceneGraphInitialized(); }));
    if (QSGRendererInterface::isApiRhiBased(window.rendererInterface()->graphicsApi())) {
        window.set_presenter(nullptr);
        SKIP("a graphics API draws it here");
    }
    SourceFrames sources;
    const auto painted = presenter.composites_painted_for_test();
    for (int i = 1; i <= 3; ++i) {
        sources["content 1"].image = slope(100, 65, i);
        presenter.set_source_frames(sources);
        CHECK(wait_until([&] { return presenter.composites_painted_for_test() >= painted + static_cast<unsigned>(i); }));
    }
    window.set_presenter(nullptr);
}
