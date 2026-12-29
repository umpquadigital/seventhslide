// A video, a live source or a web page drawn by the output's window itself,
// under the presenter's composite with a hole for it: when it can be, that the
// two together are the composite in one picture, and what is painted again.

#include <catch2/catch_test_macros.hpp>

#include "pixel_compare.hpp"
#include "scene_frame_helpers.hpp"
#include "scene_object_helpers.hpp"
#include "test_wait.hpp"

#include <seventhslide/render/output_window.hpp>
#include <seventhslide/render/presenter_view.hpp>
#include <seventhslide/render/scene_compositor.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/scene/clock_timers.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QImage>
#include <QPainter>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>

using seventhslide::canvas::ClockMode;
using seventhslide::layout::BackgroundType;
using seventhslide::render::PresentedLayers;
using seventhslide::render::PresenterView;
using seventhslide::render::ScenePresentation;
using seventhslide::render::ScenePresenter;
using seventhslide::render::PaintContext;
using seventhslide::render::SourceFrames;
using seventhslide::scene::SceneFrame;
using seventhslide::scene::SceneMode;
using seventhslide::scene::share_frame;
using seventhslide::test::largest_diff;
using seventhslide::test::plain_frame;
using seventhslide::test::solid_image;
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
    auto shape = seventhslide::test::placed(seventhslide::canvas::ObjectType::Shape, x, y, w, h);
    shape.opacity = opacity;
    shape.fill.color = color;
    return {.z = 10, .object = std::move(shape)};
}

/// Boxes, one see-through, over a background video.
[[nodiscard]] SceneFrame over_background()
{
    auto frame = plain_frame(SceneMode::Song, 320, 180);
    frame.stack_id = "top";
    frame.background.type = BackgroundType::Video;
    frame.background.video = "/static/videos/motion.mp4";
    frame.objects.push_back(box(40, 30, 90, 50, "#ffffff"));
    frame.objects.push_back(box(100, 60, 120, 70, "#c02040", 0.5));
    return frame;
}

/// ``image`` as the latest picture of ``over_background``'s video.
[[nodiscard]] SourceFrames background_picture(const QImage& image)
{
    return {{seventhslide::scene::background_video_key("/static/videos/motion.mp4"), {image, {}}}};
}

/// A stack's own video, in an area of the canvas, a box over its corner.
[[nodiscard]] SceneFrame own_video()
{
    auto frame = plain_frame(SceneMode::Video, 320, 180, "#205080");
    frame.stack_id = "top";
    frame.video = seventhslide::scene::SceneVideoMedia{
        .source = "content 1", .url = "/static/videos/clip.mp4", .area = {.x = 40, .y = 20, .width = 200, .height = 130}};
    frame.objects.push_back(box(20, 10, 60, 40, "#ffffff", 0.7));
    return frame;
}

/// The same with a live source, let go of once it is lost.
[[nodiscard]] SceneFrame own_camera()
{
    SceneFrame frame = own_video();
    frame.mode = SceneMode::Live;
    frame.live = seventhslide::scene::SceneLiveMedia{
        .source = "content 1", .area = frame.video->area, .clear_when_lost = true};
    frame.video.reset();
    return frame;
}

/// The same with a web page that fills its area.
[[nodiscard]] SceneFrame own_page()
{
    SceneFrame frame = own_video();
    frame.mode = SceneMode::Web;
    frame.web = seventhslide::scene::SceneWebMedia{
        .source = "content 1", .url = "https://example.org", .area = frame.video->area, .fit = "cover"};
    frame.video.reset();
    return frame;
}

[[nodiscard]] seventhslide::scene::SceneObject clock_of(ClockMode mode)
{
    auto clock = seventhslide::test::scene_clock();
    clock.clock_mode = mode;
    clock.w = 200;
    clock.h = 60;
    return {.z = 20, .object = std::move(clock)};
}

/// A timer that has turned to another time once it is told to.
class Turning final : public seventhslide::scene::ClockTimers {
public:
    explicit Turning(std::int64_t in_ms) : in_ms_(in_ms) {}
    void turn() { turned_ = true; }
    [[nodiscard]] std::optional<seventhslide::scene::ClockReading>
    read_clock(const seventhslide::canvas::ClockTimer& /*timer*/, std::int64_t /*now_ms*/) const override
    {
        return seventhslide::scene::ClockReading{.text = turned_ ? "8:88" : "1:11", .changes_in_ms = in_ms_};
    }

private:
    std::int64_t in_ms_;
    std::atomic<bool> turned_{false};
};

/// What a window draws of ``layers``, on whole pixels.
[[nodiscard]] QImage together(const PresentedLayers& layers)
{
    QImage out = solid_image(layers.image.size(), Qt::black);
    QPainter painter(&out);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    if (!layers.video.isNull()) {
        painter.drawImage(layers.target, layers.video, layers.source);
    }
    painter.drawImage(0, 0, layers.image);
    return out;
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

[[nodiscard]] bool layered(const ScenePresentation& pres, const PaintContext& res, int w = 640, int h = 360)
{
    return seventhslide::render::video_layer_of(pres, w, h, res) != nullptr;
}

}  // namespace

TEST_CASE("A video is a layer when it is the one thing that moves", "[render][video_layer]")
{
    const QImage image = picture(160, 90);
    SourceFrames sources = background_picture(image);
    sources["content 1"] = {image, {}};
    PaintContext res;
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
        PaintContext none;
        CHECK_FALSE(layered(ScenePresentation::still(song), none));
        CHECK_FALSE(layered(ScenePresentation::still(clip), none));
        SceneFrame still = song;
        still.background.type = BackgroundType::Color;
        CHECK_FALSE(layered(ScenePresentation::still(still), res));
    }
    SECTION("words may change over a background video, but not the background")
    {
        SceneFrame before = over_background();
        before.objects.front() = box(60, 70, 150, 60, "#20ff80");
        ScenePresentation pres = ScenePresentation::still(song);
        pres.outgoing = &before;
        pres.content_progress = 0.5;
        CHECK(layered(pres, res));
        const seventhslide::scene::SceneBackground color{.type = BackgroundType::Color};
        pres.outgoing = nullptr;
        pres.background_outgoing = &color;
        CHECK_FALSE(layered(pres, res));
    }
    SECTION("not a stack's own video while its content changes")
    {
        const SceneFrame words = [] {
            SceneFrame f = over_background();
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
    SECTION("not one in an area its design turns")
    {
        SceneFrame turned = clip;
        turned.video->area.rotation = 30;
        CHECK_FALSE(layered(ScenePresentation::still(turned), res));
    }
    SECTION("a live source, unless its loss clears it, and a web page")
    {
        const SceneFrame camera = own_camera();
        CHECK(layered(ScenePresentation::still(camera), res));
        CHECK(layered(ScenePresentation::still(own_page()), res));
        sources["content 1"].lost = true;
        CHECK_FALSE(layered(ScenePresentation::still(camera), res));
        CHECK(layered(ScenePresentation::still(own_page()), res));
    }
    SECTION("a clock may be on it, but not one that counts it down")
    {
        for (const auto mode : {ClockMode::WallClock, ClockMode::Timer, ClockMode::Countdown}) {
            CAPTURE(static_cast<int>(mode));
            SceneFrame timed = clip;
            timed.objects.push_back(clock_of(mode));
            CHECK(layered(ScenePresentation::still(timed), res) == (mode != ClockMode::Countdown));
            // Under a stack of words, and on that stack.
            SceneFrame words = song;
            words.background = {};
            ScenePresentation under = ScenePresentation::still(words);
            under.below.emplace_back().current = &timed;
            CHECK(layered(under, res) == (mode != ClockMode::Countdown));
            words.objects.push_back(clock_of(mode));
            under.below.front().current = &clip;
            CHECK(layered(under, res) == (mode != ClockMode::Countdown));
        }
    }
    SECTION("not one with words that scroll over it")
    {
        SceneFrame ticker = song;
        auto& words = ticker.objects.emplace_back().text.emplace();
        words.lines = {{{"Hello", {}}}};
        CHECK(layered(ScenePresentation::still(ticker), res));
        words.scroll.on = true;
        CHECK_FALSE(layered(ScenePresentation::still(ticker), res));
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
        out.presenter.set_source_frames(background_picture(picture(160, 100)));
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
    SECTION("a live source and a web page, see-through in places")
    {
        QImage clear = picture(100, 65);
        for (int y = 0; y < clear.height(); ++y) {
            for (int x = 0; x < clear.width() / 2; ++x) {
                clear.setPixel(x, y, qPremultiply(qRgba(x * 2, y * 3, 200, 120)));
            }
        }
        for (const SceneFrame& frame : {own_camera(), own_page()}) {
            out.presenter.present(share_frame(frame));
            out.show(clear);
            same("the whole area");
        }
        out.show(picture(130, 65));
        same("a page past its area");
        // Its area past the canvas, in bars.
        SceneFrame page = own_page();
        page.web->area = {.x = -40, .y = 20, .width = 200, .height = 180};
        out.presenter.present(share_frame(page));
        out.size = QSize(640, 480);
        out.show(picture(100, 90));
        same("a page past the canvas");
    }
    SECTION("words changing over a background video")
    {
        SceneFrame second = over_background();
        second.objects.front() = box(60, 70, 150, 60, "#20ff80", 0.8);
        out.presenter.present(share_frame(over_background()));
        out.presenter.set_source_frames(background_picture(picture(160, 90)));
        for (const auto type : {seventhslide::model::TransitionType::Fade, seventhslide::model::TransitionType::Push,
                                seventhslide::model::TransitionType::FadeThroughBlack}) {
            second.content_transition = {.type = type, .duration_ms = 60'000};
            out.presenter.present(share_frame(second));
            REQUIRE(out.presenter.is_fading());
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
        frame.objects.push_back(clock_of(ClockMode::Countdown));
        out.presenter.present(share_frame(frame));
        out.show(picture(100, 65), 10.2);
        const QImage before = together(out.layers());
        out.show(picture(100, 65), 14.7);
        const QImage after = together(out.layers());
        CHECK(largest_diff(before, after) > 100);
        CHECK(largest_diff(after, out.presenter.surface(out.size, Qt::black)) <= 2);
    }
}

TEST_CASE("A live source that is let go of when lost, over another, shows what one picture does", "[render][video_layer]")
{
    Asked out;
    ScenePresenter whole;  // asked for one picture throughout
    SceneFrame camera = own_camera();
    camera.live->source = "camera";
    SceneFrame below = own_video();
    below.stack_id = "below";
    below.objects.clear();
    camera.stacked_below.push_back(share_frame(below));
    SourceFrames frames;
    // Of one size: only what is painted round them tells them apart.
    frames["content 1"].image = picture(100, 65);
    frames["camera"].image = picture(100, 65, 90);
    const auto matches = [&] {
        for (ScenePresenter* p : {&out.presenter, &whole}) {
            p->set_source_frames(frames);
        }
        return largest_diff(together(out.layers()), whole.surface(out.size, Qt::black)) <= 2;
    };
    for (ScenePresenter* p : {&out.presenter, &whole}) {
        p->present(share_frame(camera));
    }
    for (const bool lost : {false, true, false, true}) {
        CAPTURE(lost);
        frames["camera"].lost = lost;
        CHECK(matches());
        frames["content 1"].image = picture(100, 65, lost ? 30 : 60);
        CHECK(matches());
    }
    // Alone, and nothing under it.
    camera.stacked_below.clear();
    for (ScenePresenter* p : {&out.presenter, &whole}) {
        p->present(share_frame(camera));
    }
    for (const bool lost : {false, true, false}) {
        CAPTURE(lost);
        frames["camera"].lost = lost;
        CHECK(matches());
        CHECK(out.layers().video.isNull() == lost);
    }
}

TEST_CASE("A clock over a video is painted again when it changes, not with each picture", "[render][video_layer]")
{
    Asked out;
    const auto show_clock = [&out](std::shared_ptr<const Turning> timers) {
        SceneFrame frame = own_video();
        frame.objects.push_back(clock_of(ClockMode::Timer));
        frame.clock_timers = std::move(timers);
        out.presenter.present(share_frame(frame));
        return out.layers().image;
    };
    out.show(picture(100, 65));
    const auto slow = std::make_shared<Turning>(1000);
    QImage before;
    int shade = 0;
    // Again when a round took so long that the clock's time came in it.
    CHECK(wait_until([&] {
        before = show_clock(slow);
        const auto painted = out.presenter.composites_painted_for_test();
        out.show(picture(100, 65, ++shade));
        return out.layers().image.cacheKey() == before.cacheKey()
               && out.presenter.composites_painted_for_test() == painted;
    }));

    // Presented again, as when the clock ticks.
    slow->turn();
    const QImage after = show_clock(slow);
    CHECK(largest_diff(before, after) > 100);

    // Its time comes, and only a picture of the video after it: that shows it.
    const auto quick = std::make_shared<Turning>(1);
    CHECK(largest_diff(show_clock(quick), before) == 0);
    quick->turn();
    CHECK(wait_until([&] {
        out.show(picture(100, 65));
        return largest_diff(out.layers().image, after) == 0;
    }));
}

TEST_CASE("A change over a video that comes during another starts from the picture as it stood",
          "[render][video_layer]")
{
    Asked out;
    ScenePresenter whole;  // asked for one picture throughout
    const auto both = [&](auto&& act) {
        act(out.presenter);
        act(whole);
    };
    const QImage video = picture(160, 90);
    const auto present = [&](const char* color, bool other_background) {
        SceneFrame frame = over_background();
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
    both([&](ScenePresenter& p) { p.set_source_frames(background_picture(video)); });
    present("#ffffff", false);
    CHECK(step(1.0));
    present("#ff0000", false);
    CHECK(step(0.5));
    present("#00ff00", false);
    CHECK(step(0.3));
    // To another background in the middle of that, and back.
    present("#0000ff", true);
    CHECK_FALSE(step(0.4));
    CHECK_FALSE(step(1.0));
    present("#ffff00", false);
    CHECK_FALSE(step(0.5));
    CHECK(step(1.0));
}

TEST_CASE("Stacks put in another order are painted in it", "[render][video_layer]")
{
    Asked out;
    const auto stack = [](const char* id, const char* color) {
        SceneFrame frame = plain_frame(SceneMode::Song, 320, 180, color);
        frame.stack_id = id;
        return frame;
    };
    const auto over = [&out](SceneFrame top, const SceneFrame& below) {
        top.stacked_below.push_back(share_frame(below));
        return out.presenter.present(share_frame(std::move(top)));
    };
    const SceneFrame red = stack("red", "#ff0000");
    const SceneFrame green = stack("green", "#00ff00");
    CHECK(over(red, green));
    CHECK(seventhslide::test::centre(out.layers().image) == QColor(Qt::red));
    CHECK_FALSE(over(red, green));
    CHECK(over(green, red));
    CHECK(seventhslide::test::centre(out.layers().image) == QColor(Qt::green));
}

TEST_CASE("A new picture of what a slide covers paints nothing, and shows once the slide goes", "[render][video_layer]")
{
    Asked out;
    ScenePresenter& presenter = out.presenter;
    const auto song = [](const std::string& color) {
        SceneFrame frame = plain_frame(SceneMode::Song, 320, 180, color);
        frame.stack_id = "song";
        return frame;
    };
    SceneFrame camera = own_camera();
    camera.stack_id = "camera";
    const auto present = [&](SceneFrame top) {
        top.stacked_below.push_back(share_frame(camera));
        presenter.present(share_frame(std::move(top)));
    };
    int shade = 0;
    // Whether a new picture of the camera is a change of the output's.
    const auto moves = [&] {
        const auto before = presenter.revision();
        out.show(solid_image({100, 65}, QColor(++shade, 200, 0)));
        return presenter.revision() != before;
    };
    const auto shown = [&] { return seventhslide::test::centre(presenter.surface(out.size, Qt::black)); };

    present(song("#204060"));
    CHECK_FALSE(moves());
    CHECK(shown() == QColor("#204060"));

    SECTION("shown at once when it cuts, and with the change when it fades")
    {
        const auto painted = presenter.composites_painted_for_test();
        CHECK_FALSE(moves());
        CHECK(shown() == QColor("#204060"));
        CHECK(presenter.composites_painted_for_test() == painted);
        presenter.present(share_frame(camera));
        CHECK(shown() == QColor(shade, 200, 0));
        CHECK(moves());

        SceneFrame clear = song({});
        clear.background_transition = {.type = seventhslide::model::TransitionType::Fade, .duration_ms = 60'000};
        present(song("#204060"));
        CHECK_FALSE(moves());
        present(clear);
        CHECK(moves());
        presenter.set_fade_progress_for_test(1.0);
        CHECK(shown() == QColor(shade, 200, 0));
        // Coming in, it covers once it is in.
        SceneFrame back = song("#204060");
        back.background_transition = clear.background_transition;
        present(back);
        CHECK(moves());
        presenter.set_fade_progress_for_test(1.0);
        CHECK_FALSE(moves());
    }
    SECTION("nothing see-through covers it, nor a picture, a video or a blank")
    {
        present(song("rgba(32, 64, 96, 0.9)"));
        CHECK(moves());
        SceneFrame other = song("#204060");
        other.background.type = BackgroundType::Image;
        present(other);
        CHECK(moves());
        other.background.type = BackgroundType::Video;
        present(other);
        CHECK(moves());
        SceneFrame blank = song("#204060");
        blank.is_blank = true;
        present(blank);
        CHECK(moves());
        SceneFrame live = own_camera();
        live.live->source = "another";
        present(live);
        CHECK(moves());
        live.live->clear_when_lost = false;
        present(live);
        CHECK_FALSE(moves());
    }
    SECTION("one that is frozen keeps its picture under the slide")
    {
        const QColor held(shade, 200, 0);
        camera.is_frozen = true;
        present(song("#204060"));
        CHECK_FALSE(moves());
        presenter.present(share_frame(camera));
        CHECK(shown() == held);
        camera.is_frozen = false;
        presenter.present(share_frame(camera));
        CHECK(shown() == QColor(shade, 200, 0));
    }
    SECTION("the slide hides it in the bars beside the canvas too")
    {
        camera.live->area = {.x = -40, .y = -40, .width = 400, .height = 260};
        out.size = QSize(640, 480);
        present(song("#204060"));
        const QImage before = presenter.surface(out.size, Qt::black);
        CHECK_FALSE(moves());
        CHECK(before == solid_image(out.size, QColor("#204060")));
    }
    SECTION("a clock on the slide is painted when its time comes")
    {
        SceneFrame timed = song("#204060");
        timed.objects.push_back(clock_of(ClockMode::Timer));
        const auto quick = std::make_shared<Turning>(1);
        timed.clock_timers = quick;
        present(timed);
        const QImage before = presenter.surface(out.size, Qt::black);
        quick->turn();
        CHECK(wait_until([&] {
            moves();
            return largest_diff(presenter.surface(out.size, Qt::black), before) > 100;
        }));
    }
    SECTION("moved over the slide, it shows")
    {
        SceneFrame over = camera;
        over.background = {};
        over.stacked_below.push_back(share_frame(song("#204060")));
        presenter.present(share_frame(over));
        CHECK(shown() == QColor(shade, 200, 0));
        CHECK(moves());
    }
}

TEST_CASE("Words and the video under them are of one moment", "[render][video_layer]")
{
    Asked out;
    out.presenter.present(share_frame(own_video()));
    out.show(picture(100, 65));
    const QImage first = out.presenter.surface(out.size, Qt::black);

    // Asked for, and another item's words and picture come before it does.
    std::optional<PresentedLayers> got;
    out.presenter.request_layers(*out.seat, out.size, Qt::black, {}, true, &out.context,
                                 [&got](PresentedLayers shown) { got = std::move(shown); });
    SceneFrame next = own_video();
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
    /// The window comes to show the composite in one picture. The software
    /// renderer, which no output window leaves its video to, blurs the edge of
    /// a picture it draws on its side: there, all but a line round the video.
    [[nodiscard]] bool shows_it()
    {
        return wait_until([&] {
            const QImage shown = window.grabWindow().convertToFormat(QImage::Format_RGB32);
            const QImage whole = presenter.surface(view->pixel_size(), Qt::black, view->view())
                                     .convertToFormat(QImage::Format_RGB32);
            if (view->view().on_side()
                && !QSGRendererInterface::isApiRhiBased(window.rendererInterface()->graphicsApi())) {
                return seventhslide::test::count_differing(shown, whole, 4) < 2 * (shown.width() + shown.height());
            }
            return largest_diff(shown, whole) <= 4;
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
    Shown out;
    out.presenter.present(share_frame(own_video()));
    out.play(slope(100, 65, 40));
    CHECK(out.shows_it());
    out.play(slope(100, 65, 200));
    CHECK(out.shows_it());

    SECTION("to a background video, to a still, and back")
    {
        out.presenter.set_source_frames(background_picture(slope(160, 90, 90)));
        out.presenter.present(share_frame(over_background()));
        CHECK(out.shows_it());
        SceneFrame still = over_background();
        still.background.type = BackgroundType::Color;
        still.background.color = "#405060";
        out.presenter.present(share_frame(still));
        CHECK(out.shows_it());
        out.presenter.present(share_frame(over_background()));
        CHECK(out.shows_it());
    }
    SECTION("to a live source and a web page")
    {
        for (const SceneFrame& frame : {own_camera(), own_page()}) {
            out.presenter.present(share_frame(frame));
            CHECK(out.shows_it());
            out.play(slope(100, 65, 120));
            CHECK(out.shows_it());
        }
    }
    SECTION("turned")
    {
        for (const int degrees : {90, 180, 270}) {
            CAPTURE(degrees);
            out.view->set_view({.rotation = degrees});
            CHECK(out.shows_it());
            out.play(slope(100, 65, degrees / 2));
            CHECK(out.shows_it());
        }
    }
    SECTION("in an area its design turns")
    {
        SceneFrame turned = own_video();
        turned.video->area.rotation = 30;
        out.presenter.present(share_frame(turned));
        CHECK(out.shows_it());
        out.play(slope(100, 65, 120));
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
