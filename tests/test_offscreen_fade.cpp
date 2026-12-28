#include <catch2/catch_test_macros.hpp>

#include "pixel_compare.hpp"
#include "recording_sink.hpp"
#include "scene_frame_helpers.hpp"
#include "scene_object_helpers.hpp"
#include "test_wait.hpp"

#include <seventhslide/canvas/object.hpp>
#include <seventhslide/model/transition.hpp>
#include <seventhslide/render/offscreen_sink.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/render/scene_compositor.hpp>
#include <seventhslide/scene/scene_builder.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QColor>
#include <QElapsedTimer>
#include <QImage>
#include <QPoint>
#include <QRgb>
#include <QSize>

#include <chrono>
#include <memory>
#include <utility>

using seventhslide::layout::BackgroundType;
using seventhslide::render::next_tick_due;
using seventhslide::render::OffscreenSink;
using seventhslide::render::ScenePresenter;
using seventhslide::render::SourceFrames;
using seventhslide::scene::SceneFrame;
using seventhslide::scene::SceneMode;
using seventhslide::test::RecordingSink;
using seventhslide::test::make_line_box;
using seventhslide::test::plain_frame;
using seventhslide::test::sans_family;
using seventhslide::test::run_events_for;
using seventhslide::test::solid_image;
using namespace std::chrono_literals;

namespace {

constexpr int k_canvas_w = 200;
constexpr int k_canvas_h = 100;

/// A sink already sending the test canvas at its own size.
struct StartedSink : RecordingSink {
    StartedSink() { REQUIRE(start(QStringLiteral("test"), QSize(k_canvas_w, k_canvas_h))); }
};

/// A frame whose only content is one big word in ``color``. Two frames that
/// differ just in colour paint the same glyphs in the same place, so a single
/// pixel tells us cleanly what is on screen. An empty ``background`` is
/// see-through.
[[nodiscard]] SceneFrame make_frame(const std::string& color,
                                    bool enable_fade,
                                    int duration_ms,
                                    const std::string& background = "#000000")
{
    auto frame = plain_frame(SceneMode::Song, k_canvas_w, k_canvas_h, background);
    frame.content_transition = seventhslide::model::transition_from_fade(enable_fade, duration_ms);
    frame.text = make_line_box({.width = k_canvas_w,
                                .height = k_canvas_h,
                                .font_family = sans_family(),
                                .font_size = 64,
                                .color = color},
                               "W");
    return frame;
}

/// ``frame`` showing video item ``source``: its pictures come by that key.
void show_video(SceneFrame& frame, const std::string& source = "content 1")
{
    frame.mode = SceneMode::Video;
    frame.video = seventhslide::scene::SceneVideoMedia{.source = source,
                                                       .url = "/static/videos/clip.mp4"};
}

/// ``image`` as the latest picture of video item "content 1".
[[nodiscard]] SourceFrames video_picture(const QImage& image)
{
    return {{"content 1", {image, {}}}};
}

/// ``image`` as the latest picture of the background video at ``url``; null
/// while it plays without one yet.
[[nodiscard]] SourceFrames background_picture(const std::string& url, const QImage& image)
{
    return {{seventhslide::scene::background_video_key(url), {image, {}}}};
}

/// Where the glyph is: the pixel carrying the most of ``channel``.
[[nodiscard]] QPoint brightest(const QImage& img, int (*channel)(QRgb))
{
    QPoint best;
    int best_value = 0;
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            const int value = channel(img.pixel(x, y));
            if (value > best_value) {
                best_value = value;
                best = {x, y};
            }
        }
    }
    REQUIRE(best_value > 0);
    return best;
}

/// Cut ``sink`` to red, fade it to blue over 300 ms on its keepalive tick
/// alone, and say how many pictures it delivered between the fade's first
/// and its last (none when the first came after the fade was over). The
/// fade takes its whole time.
[[nodiscard]] int pictures_mid_fade(RecordingSink& sink)
{
    sink.present(seventhslide::scene::share_frame(make_frame("#ff0000", false, 300)));
    REQUIRE_FALSE(sink.presenter().is_fading());
    const int before = sink.changed_deliveries();
    QElapsedTimer fading_for;
    fading_for.start();
    sink.present(seventhslide::scene::share_frame(make_frame("#0000ff", true, 300)));
    REQUIRE(sink.presenter().is_fading());
    REQUIRE(seventhslide::test::wait_until([&] { return !sink.presenter().is_fading(); },
                                           seventhslide::test::scaled(5000)));
    CHECK(fading_for.elapsed() >= 300);
    return sink.changed_deliveries() - before - 2;
}

}  // namespace

TEST_CASE("a background a blank takes goes and comes back with the content",
          "[render][offscreen][fade][transition]")
{
    // The content fades and the background theme cuts, on a keyed output, so
    // what is left once it has gone is nothing at all.
    RecordingSink sink;
    sink.keyed = true;
    REQUIRE(sink.start(QStringLiteral("test"), QSize(k_canvas_w, k_canvas_h)));
    const auto shown = make_frame("#ffffff", true, 500, "#ff0000");
    // A corner, away from the glyph in the middle.
    const auto corner = [&sink] { return sink.last().pixel(2, 2); };

    sink.present(seventhslide::scene::share_frame(shown));
    REQUIRE(qAlpha(corner()) == 255);

    SECTION("taken, it fades out and in again")
    {
        auto blank = shown;
        seventhslide::scene::apply_scene_blank(blank, true);
        sink.present(seventhslide::scene::share_frame(blank));
        sink.set_fade_progress_for_test(0.5);
        CHECK(qAlpha(corner()) > 60);
        CHECK(qAlpha(corner()) < 200);
        sink.set_fade_progress_for_test(1.0);
        CHECK(qAlpha(corner()) == 0);

        sink.present(seventhslide::scene::share_frame(shown));
        sink.set_fade_progress_for_test(0.5);
        CHECK(qAlpha(corner()) > 60);
        CHECK(qAlpha(corner()) < 200);
        sink.set_fade_progress_for_test(1.0);
        CHECK(qAlpha(corner()) == 255);
    }
    SECTION("kept, it holds still")
    {
        auto blank = shown;
        seventhslide::scene::apply_scene_blank(blank);
        sink.present(seventhslide::scene::share_frame(blank));
        sink.set_fade_progress_for_test(0.5);
        CHECK(corner() == qRgb(255, 0, 0));
        const int words = qGreen(sink.last().pixel(brightest(sink.last(), qGreen)));
        CHECK(words > 60);
        CHECK(words < 200);
    }
}

TEST_CASE("a background a blank is taking, asked back, has only as far to go as it had come",
          "[render][offscreen][fade][transition]")
{
    // A fade of a minute, asked back a hundredth of the way in: there at once
    // but for that hundredth, and whole long before the minute is up.
    StartedSink sink;
    const auto shown = make_frame("#ffffff", true, 60'000, "#ff0000");
    auto blank = shown;
    seventhslide::scene::apply_scene_blank(blank, true);
    const auto red = [&sink] { return qRed(sink.last().pixel(2, 2)); };
    sink.present(seventhslide::scene::share_frame(shown));
    REQUIRE(red() == 255);
    sink.present(seventhslide::scene::share_frame(blank));
    sink.set_fade_progress_for_test(0.01);
    sink.present(seventhslide::scene::share_frame(shown));
    CHECK(red() > 240);
    CHECK(seventhslide::test::wait_until([&] { return red() == 255; },
                                         seventhslide::test::scaled(10'000)));
}

TEST_CASE("a stack under a background a blank takes never shows as it goes and comes back",
          "[render][offscreen][fade][transition]")
{
    StartedSink sink;
    auto covered = make_frame("#00ff00", false, 0, "#00ff00");
    covered.stack_id = "main";
    auto shown = make_frame("#ffffff", true, 500, "#ff0000");
    shown.stack_id = "top";
    // As the session blanks an output: the covered stack is not on the frame.
    auto blank = shown;
    seventhslide::scene::apply_scene_blank(blank, true);
    shown.stacked_below.push_back(seventhslide::scene::share_frame(covered));
    const auto corner = [&sink] { return sink.last().pixel(2, 2); };

    sink.present(seventhslide::scene::share_frame(shown));
    REQUIRE(corner() == qRgb(255, 0, 0));
    for (const auto& next : {blank, shown}) {
        INFO("blank " << next.is_blank);
        sink.present(seventhslide::scene::share_frame(next));
        REQUIRE(sink.presenter().is_fading());
        sink.set_fade_progress_for_test(0.5);
        CHECK(qRed(corner()) > 60);
        CHECK(qRed(corner()) < 200);
        CHECK(qGreen(corner()) == 0);
        sink.set_fade_progress_for_test(1.0);
        CHECK(corner() == (next.is_blank ? qRgb(0, 0, 0) : qRgb(255, 0, 0)));
    }

    // Nor when the background alone comes back, the blank still up.
    sink.present(seventhslide::scene::share_frame(blank));
    sink.set_fade_progress_for_test(1.0);
    auto kept = shown;
    seventhslide::scene::apply_scene_blank(kept);
    kept.background_transition = kept.content_transition;
    sink.present(seventhslide::scene::share_frame(kept));
    REQUIRE(sink.presenter().is_fading());
    sink.set_fade_progress_for_test(0.5);
    CHECK(qRed(corner()) > 60);
    CHECK(qGreen(corner()) == 0);
}

TEST_CASE("an object a blank leaves up holds still while the slide goes and comes back",
          "[render][offscreen][fade][transition]")
{
    using seventhslide::model::TransitionType;
    for (const auto type : {TransitionType::Fade, TransitionType::Push}) {
        INFO("transition " << static_cast<int>(type));
        StartedSink sink;
        auto shown = make_frame("#ffffff", true, 500);
        shown.content_transition.type = type;
        // A green square on the left and a red one on the right, which goes.
        for (const bool stays : {true, false}) {
            seventhslide::scene::SceneObject so;
            so.id = stays ? "te_kept" : "te_goes";
            so.ignores_blank = stays;
            so.transition = seventhslide::model::transition_from_fade(true, 500);
            auto shape = seventhslide::test::placed(seventhslide::canvas::ObjectType::Shape,
                                                    stays ? 0 : k_canvas_w - 20, 0, 20, 20);
            shape.fill.color = stays ? "#00ff00" : "#ff0000";
            so.object = std::move(shape);
            shown.objects.push_back(so);
        }
        auto blank = shown;
        seventhslide::scene::apply_scene_blank(blank);
        const auto kept = [&sink] { return sink.last().pixel(10, 10); };
        const auto going = [&sink] { return sink.last().pixel(k_canvas_w - 10, 10); };
        const QRgb green = qRgb(0, 255, 0);

        sink.present(seventhslide::scene::share_frame(shown));
        REQUIRE(kept() == green);
        REQUIRE(qRed(going()) == 255);

        sink.present(seventhslide::scene::share_frame(blank));
        REQUIRE(sink.presenter().is_fading());
        sink.set_fade_progress_for_test(0.5);
        CHECK(kept() == green);
        CHECK(qRed(going()) > 60);
        CHECK(qRed(going()) < 200);
        sink.set_fade_progress_for_test(1.0);
        CHECK(kept() == green);
        CHECK(qRed(going()) == 0);

        sink.present(seventhslide::scene::share_frame(shown));
        REQUIRE(sink.presenter().is_fading());
        sink.set_fade_progress_for_test(0.5);
        CHECK(kept() == green);
        CHECK(qRed(going()) < 200);
    }
}

TEST_CASE("the keepalive tick runs a fade to completion on the wall clock", "[render][offscreen][fade]")
{
    auto sink = std::make_unique<StartedSink>();

    // The sink has no animation framework: its keepalive is what walks the
    // fade forward, so it must re-render while one is in flight, on the
    // fade's grid of steps, and not only once it is over.
    int mid_fade = pictures_mid_fade(*sink);
    if (mid_fade <= 0) {
        // A busy computer can hold back every tick of a 300 ms fade, which
        // seldom happens twice: a new sink fades again, and fails if it shows
        // nothing mid-fade too. A keepalive that does not re-render mid-fade
        // fails both.
        WARN("No picture mid-fade (" << mid_fade << "); fading again");
        sink = std::make_unique<StartedSink>();
        mid_fade = pictures_mid_fade(*sink);
    }
    CHECK(mid_fade > 0);

    REQUIRE(qRed(sink->last().pixel(brightest(sink->last(), qBlue))) < 30);
}

TEST_CASE("offscreen sinks of one rate tick together, whenever each started", "[render][offscreen]")
{
    using seventhslide::render::next_beat;
    using time_point = std::chrono::steady_clock::time_point;
    const auto on_beat = [](time_point at, std::chrono::nanoseconds every) {
        return at.time_since_epoch() % every == 0ns;
    };
    for (const std::chrono::nanoseconds every : {std::chrono::nanoseconds(33ms), 16683333ns}) {
        INFO(every.count());
        const time_point tick = next_beat(time_point{1h}, every);
        CHECK(on_beat(tick, every));
        CHECK(tick > time_point{1h});
        CHECK(tick <= time_point{1h} + every);
        // Started anywhere between two ticks, each sink's next is the same.
        CHECK(next_beat(tick - every + 1ns, every) == tick);
        CHECK(next_beat(tick - 1ns, every) == tick);
        // On a tick, the next is a whole period on.
        CHECK(next_beat(tick, every) == tick + every);

        // Late by less than a period, the next is a period after it was due.
        CHECK(next_tick_due(tick + 1ms, every, tick + 10ms) == tick + 1ms + every);
        // Held up past several ticks, it goes on at the beat's next one.
        const time_point late = tick + 10 * every + 3ms;
        const time_point after = next_tick_due(tick, every, late);
        CHECK(on_beat(after, every));
        CHECK(after > late);
        CHECK(after <= late + every);
    }
}

TEST_CASE("re-presenting an identical frame is not a new picture", "[render][offscreen][fade]")
{
    StartedSink sink;
    sink.present(seventhslide::scene::share_frame(make_frame("#ff0000", true, 500)));

    const int settled_changed = sink.changed_deliveries();
    sink.present(seventhslide::scene::share_frame(make_frame("#ff0000", true, 500)));
    REQUIRE_FALSE(sink.presenter().is_fading());
    REQUIRE(sink.changed_deliveries() == settled_changed);
}

TEST_CASE("a frozen output holds its video frame on every destination", "[render][offscreen][freeze]")
{
    ScenePresenter presenter;
    SceneFrame frame = make_frame("#ff0000", false, 0);
    show_video(frame);
    frame.background.type = BackgroundType::Video;
    frame.background.video = "a.mp4";
    frame.is_frozen = true;
    presenter.present(seventhslide::scene::share_frame(frame));

    QImage video = solid_image({4, 4}, Qt::green);
    const auto frozen_revision = presenter.revision();
    auto pictures = background_picture("a.mp4", video);
    pictures.merge(video_picture(video));
    presenter.set_source_frames(pictures);
    REQUIRE(presenter.revision() == frozen_revision);

    frame.is_frozen = false;
    presenter.present(seventhslide::scene::share_frame(frame));
    const auto live_revision = presenter.revision();
    video = video.copy();
    presenter.set_source_frames(video_picture(video));
    REQUIRE(presenter.revision() != live_revision);
}

TEST_CASE("the last picture of a background video that stopped is in the change from it, and in no other",
          "[render][offscreen][fade][video]")
{
    ScenePresenter presenter;
    const auto show = [&](int slide, const std::string& background, bool fade) {
        auto frame = make_frame("#ffffff", false, 0, background);
        frame.slide_index = slide;
        if (background.ends_with(".mp4")) {
            frame.background.type = BackgroundType::Video;
            frame.background.video = background;
            frame.background.color = "#00ff00";
        }
        frame.background_transition = seventhslide::model::transition_from_fade(fade, 500);
        presenter.present(seventhslide::scene::share_frame(std::move(frame)));
    };
    const auto corner = [&] {
        return presenter.surface(QSize(k_canvas_w, k_canvas_h), Qt::black).pixelColor(2, 2);
    };
    QImage picture = solid_image({4, 4}, Qt::blue);

    show(0, "a.mp4", false);
    presenter.set_source_frames(background_picture("a.mp4", picture));
    REQUIRE(corner() == QColor(Qt::blue));

    // Stopped, then the frame without it: again with each frame after.
    presenter.set_source_frames({});
    show(0, "#ff0000", true);
    presenter.set_fade_progress_for_test(0.0);
    CHECK(corner() == QColor(Qt::blue));
    presenter.set_source_frames({});
    show(1, "#ff0000", true);
    presenter.set_fade_progress_for_test(0.0);
    CHECK(corner() == QColor(Qt::blue));

    // Over, it is gone: another video shows its color until it has a picture.
    presenter.set_fade_progress_for_test(1.0);
    CHECK(corner() == QColor(Qt::red));
    presenter.set_source_frames(background_picture("b.mp4", {}));
    show(0, "b.mp4", false);
    CHECK(corner() == QColor(Qt::green));

    // Nor is it shown as a video whose file is missing.
    presenter.set_source_frames(background_picture("b.mp4", picture));
    REQUIRE(corner() == QColor(Qt::blue));
    presenter.set_source_frames({});
    show(0, "missing.mp4", true);
    presenter.set_fade_progress_for_test(0.5);
    CHECK(corner().green() > 100);
    presenter.set_fade_progress_for_test(1.0);
    CHECK(corner() == QColor(Qt::green));
}

TEST_CASE("one background video changes to another, each with its own picture",
          "[render][offscreen][fade][video]")
{
    ScenePresenter presenter;
    const auto show = [&](const std::string& video, bool fade) {
        auto frame = make_frame("#ffffff", false, 0);
        frame.background.type = BackgroundType::Video;
        frame.background.video = video;
        frame.background_transition = seventhslide::model::transition_from_fade(fade, 500);
        presenter.present(seventhslide::scene::share_frame(std::move(frame)));
    };
    const auto corner = [&] {
        return presenter.surface(QSize(k_canvas_w, k_canvas_h), Qt::black).pixelColor(2, 2);
    };
    const QImage red = solid_image({4, 4}, Qt::red);
    const QImage blue = solid_image({4, 4}, Qt::blue);
    show("a.mp4", false);
    presenter.set_source_frames(background_picture("a.mp4", blue));

    SECTION("in a fade, and back again in the middle of it")
    {
        presenter.set_source_frames(background_picture("b.mp4", red));
        show("b.mp4", true);
        presenter.set_fade_progress_for_test(0.5);
        CHECK(corner().red() > 100);
        CHECK(corner().blue() > 50);

        // Started again, it has no picture yet but the last it had.
        presenter.set_source_frames(background_picture("a.mp4", {}));
        show("a.mp4", true);
        presenter.set_fade_progress_for_test(0.0);
        CHECK(corner() == QColor(Qt::red));
        presenter.set_fade_progress_for_test(1.0);
        CHECK(corner() == QColor(Qt::blue));
    }
    SECTION("in a cut, the last picture until the next has one")
    {
        presenter.set_source_frames(background_picture("b.mp4", {}));
        CHECK(corner() == QColor(Qt::blue));
        show("b.mp4", false);
        CHECK(corner() == QColor(Qt::blue));
        presenter.set_source_frames(background_picture("b.mp4", red));
        CHECK(corner() == QColor(Qt::red));
    }
}

TEST_CASE("a frozen output holds its background video's picture through a blank that takes it",
          "[render][offscreen][freeze][video]")
{
    ScenePresenter presenter;
    SceneFrame frame = make_frame("#ffffff", false, 0);
    frame.background.type = BackgroundType::Video;
    frame.background.video = "a.mp4";
    frame.background_blanks = true;
    const auto present = [&](const SceneFrame& next) {
        presenter.present(seventhslide::scene::share_frame(next));
    };
    const auto corner = [&] {
        return presenter.surface(QSize(k_canvas_w, k_canvas_h), Qt::black).pixelColor(2, 2);
    };
    // Opened frozen, as a window put up during the freeze is.
    presenter.set_source_frames(background_picture("a.mp4", solid_image({4, 4}, Qt::blue)));
    frame.is_frozen = true;
    present(frame);

    SceneFrame blank = frame;
    seventhslide::scene::apply_scene_blank(blank);
    present(blank);
    CHECK(corner() == QColor(Qt::black));
    presenter.set_source_frames(background_picture("a.mp4", solid_image({4, 4}, Qt::red)));
    present(frame);
    CHECK(corner() == QColor(Qt::blue));

    SECTION("and thaws to the video's latest")
    {
        frame.is_frozen = false;
        present(frame);
        CHECK(corner() == QColor(Qt::red));
    }
    SECTION("and through a cut to a video without one yet")
    {
        frame.background.video = "b.mp4";
        presenter.set_source_frames(background_picture("b.mp4", {}));
        present(frame);
        CHECK(corner() == QColor(Qt::blue));
    }
    SECTION("and shows it until the video it thaws to has one")
    {
        frame.is_frozen = false;
        frame.background.video = "b.mp4";
        presenter.set_source_frames(background_picture("b.mp4", {}));
        present(frame);
        CHECK(corner() == QColor(Qt::blue));
        presenter.set_source_frames(background_picture("b.mp4", solid_image({4, 4}, Qt::red)));
        CHECK(corner() == QColor(Qt::red));
    }
}

TEST_CASE("a frozen stack holds its own video, not the others'", "[render][offscreen][freeze]")
{
    QImage green = solid_image({4, 4}, Qt::green);
    QImage blue = solid_image({4, 4}, Qt::blue);
    const auto pictures = [](const QImage& left, const QImage& right) {
        return SourceFrames{{"content 1", {left, {}}}, {"content 2", {right, {}}}};
    };
    // Each video in its half of the canvas; a corner of each half is clear of
    // the word every test frame shows in the middle.
    const auto in_half = [](SceneFrame& frame, const char* source, int x) {
        show_video(frame, source);
        frame.video->area = {.enabled = true, .x = x, .y = 0, .width = 100, .height = 100};
    };
    const auto colour_at = [](ScenePresenter& presenter, int x) {
        return QColor(presenter.surface(QSize(k_canvas_w, k_canvas_h), QColor(Qt::black))
                          .pixel(x, 10));
    };

    // A video under a lower third that is frozen: the video plays on.
    SceneFrame video = make_frame("#ff0000", false, 0);
    in_half(video, "content 1", 0);
    SceneFrame third = make_frame("#ff0000", false, 0, "");
    third.is_frozen = true;
    third.stacked_below.push_back(seventhslide::scene::share_frame(video));
    ScenePresenter presenter;
    presenter.present(seventhslide::scene::share_frame(third));
    presenter.set_source_frames(pictures(green, green));
    REQUIRE(colour_at(presenter, 10) == QColor(Qt::green));
    auto before = presenter.revision();
    presenter.set_source_frames(pictures(blue, green));
    CHECK(presenter.revision() > before);
    CHECK(colour_at(presenter, 10) == QColor(Qt::blue));

    // The video's own stack frozen, under one that is not: it holds the
    // picture it had when it froze, while the video over it plays on.
    SceneFrame held = make_frame("#ff0000", false, 0);
    in_half(held, "content 1", 0);
    SceneFrame over = make_frame("#ff0000", false, 0, "");
    in_half(over, "content 2", 100);
    over.stacked_below.push_back(seventhslide::scene::share_frame(held));
    ScenePresenter second;
    second.present(seventhslide::scene::share_frame(over));
    second.set_source_frames(pictures(green, green));
    REQUIRE(colour_at(second, 10) == QColor(Qt::green));
    held.is_frozen = true;
    over.stacked_below.front() = seventhslide::scene::share_frame(held);
    second.present(seventhslide::scene::share_frame(over));
    before = second.revision();
    second.set_source_frames(pictures(blue, green));
    CHECK(second.revision() == before);
    CHECK(colour_at(second, 10) == QColor(Qt::green));
    second.set_source_frames(pictures(blue, blue));
    CHECK(second.revision() > before);
    CHECK(colour_at(second, 190) == QColor(Qt::blue));
    CHECK(colour_at(second, 10) == QColor(Qt::green));
}

TEST_CASE("an output repaints only for the video pictures it paints", "[render][offscreen][video]")
{
    ScenePresenter presenter;
    SceneFrame frame = make_frame("#ff0000", false, 0);
    frame.background.type = BackgroundType::Color;
    presenter.present(seventhslide::scene::share_frame(frame));

    QImage clip = solid_image({4, 4}, Qt::green);
    QImage motion = solid_image({4, 4}, Qt::blue);

    // A song on a plain background paints neither, however they tick.
    const auto still = presenter.revision();
    presenter.set_source_frames(video_picture(clip));
    presenter.set_source_frames(background_picture("a.mp4", motion));
    REQUIRE(presenter.revision() == still);
    // Nor its end.
    presenter.set_source_frames({});
    presenter.present(seventhslide::scene::share_frame(frame));
    REQUIRE(presenter.revision() == still);

    // Showing the clip, its next picture moves it, and the background's does not.
    show_video(frame);
    presenter.present(seventhslide::scene::share_frame(frame));
    auto before = presenter.revision();
    clip = clip.copy();
    const auto both = [&] {
        SourceFrames pictures = background_picture("a.mp4", motion);
        pictures.merge(video_picture(clip));
        return pictures;
    };
    presenter.set_source_frames(both());
    REQUIRE(presenter.revision() > before);
    before = presenter.revision();
    motion = motion.copy();
    presenter.set_source_frames(both());
    REQUIRE(presenter.revision() == before);

    // Another stack's video, which this output does not show, does not move it.
    presenter.set_source_frames({{"content 1", {clip, {}}}, {"content 2", {motion, {}}}});
    REQUIRE(presenter.revision() == before);

    // A song on the moving background: the other way round.
    frame.mode = SceneMode::Song;
    frame.video.reset();
    frame.background.type = BackgroundType::Video;
    frame.background.video = "a.mp4";
    presenter.present(seventhslide::scene::share_frame(frame));
    before = presenter.revision();
    motion = motion.copy();
    presenter.set_source_frames(both());
    REQUIRE(presenter.revision() > before);
    before = presenter.revision();
    clip = clip.copy();
    presenter.set_source_frames(both());  // the background picture it has
    REQUIRE(presenter.revision() == before);

    // Nor does the background video another output shows.
    SourceFrames others = both();
    others.merge(background_picture("b.mp4", clip));
    presenter.set_source_frames(others);
    REQUIRE(presenter.revision() == before);
}

TEST_CASE("a repeat video frame does not re-deliver to a destination", "[render][offscreen][video]")
{
    StartedSink sink;
    SceneFrame showing = make_frame("#ff0000", false, 0);
    show_video(showing);
    sink.present(seventhslide::scene::share_frame(showing));

    QImage frame = solid_image({k_canvas_w, k_canvas_h}, Qt::green);
    sink.presenter().set_source_frames(video_picture(frame));
    // A corner, clear of the words in the middle.
    const auto shows = [&](int r, int g, int b) {
        return !sink.last().isNull() && seventhslide::test::nearly_rgb(sink.last().pixel(2, 2), r, g, b);
    };
    REQUIRE(seventhslide::test::wait_until([&] { return shows(0, 255, 0); }, 5000));
    const int changed_after_first = sink.changed_deliveries();

    // Several ticks holding the same frame: keepalives still go out (the
    // transport must not starve), but none of them counts as a changed picture.
    const int deliveries_before = sink.deliveries();
    for (int i = 0; i < 4; ++i) {
        sink.presenter().set_source_frames(video_picture(frame));
        run_events_for(40);
    }
    REQUIRE(seventhslide::test::wait_until([&] { return sink.deliveries() > deliveries_before; }, 5000));
    REQUIRE(sink.changed_deliveries() == changed_after_first);

    // ...and the clip advancing is still seen.
    QImage next = solid_image({k_canvas_w, k_canvas_h}, Qt::blue);
    sink.presenter().set_source_frames(video_picture(next));
    REQUIRE(seventhslide::test::wait_until([&] { return shows(0, 0, 255); }, 5000));
    CHECK(sink.changed_deliveries() > changed_after_first);
}

TEST_CASE("a keyed offscreen sink cross-fades over a transparent letterbox", "[render][offscreen][fade][ndi]")
{
    RecordingSink sink;
    sink.keyed = true;
    // A canvas narrower than the output leaves real letterbox bars to key.
    REQUIRE(sink.start(QStringLiteral("test"), QSize(k_canvas_w * 2, k_canvas_h)));

    sink.present(seventhslide::scene::share_frame(make_frame("#ff0000", true, 500, "")));
    sink.present(seventhslide::scene::share_frame(make_frame("#0000ff", true, 500, "")));
    REQUIRE(sink.presenter().is_fading());
    sink.set_fade_progress_for_test(0.5);

    // The bars stay fully transparent mid-fade - a switcher keys them out.
    REQUIRE(qAlpha(sink.last().pixel(1, k_canvas_h / 2)) == 0);

    // And the glyph itself blends without picking up a dark fringe from the
    // letterbox: premultiplied compositing, not straight-alpha over black.
    const QRgb mid = sink.last().pixel(brightest(sink.last(), qRed));
    REQUIRE(qAlpha(mid) > 0);
    REQUIRE(qRed(mid) > 30);
    REQUIRE(qBlue(mid) > 30);
}

TEST_CASE("a keyed offscreen sink says when nothing in its picture is see-through",
          "[render][offscreen][ndi]")
{
    RecordingSink sink;
    sink.keyed = true;
    int changes = 0;
    QObject::connect(&sink, &OffscreenSink::statusChanged, [&changes] { ++changes; });
    REQUIRE(sink.start(QStringLiteral("test"), QSize(k_canvas_w, k_canvas_h)));

    // Words over a transparent background key over the program.
    sink.present(seventhslide::scene::share_frame(make_frame("#ffffff", false, 0, "")));
    sink.settle();
    CHECK_FALSE(sink.solid_key());
    CHECK(changes == 0);
    // Over an opaque one, keyed, they cover all of it.
    sink.present(seventhslide::scene::share_frame(make_frame("#ffffff", false, 0, "#000000")));
    sink.settle();
    CHECK(sink.solid_key());
    CHECK(changes == 1);

    // Sound alone sends no picture to key; pictures again, the same one.
    sink.set_video_enabled(false);
    CHECK_FALSE(sink.solid_key());
    CHECK(changes == 2);
    sink.set_video_enabled(true);
    sink.settle();
    CHECK(sink.solid_key());
    sink.stop();
    CHECK_FALSE(sink.solid_key());

    // Not keyed, an opaque picture is only a picture.
    StartedSink plain;
    plain.present(seventhslide::scene::share_frame(make_frame("#ffffff", false, 0, "#000000")));
    plain.settle();
    CHECK_FALSE(plain.solid_key());
}

TEST_CASE("destinations sharing an output composite the scene once", "[render][offscreen][fade]")
{
    // What OutputWindowHost does for every offscreen destination of one output.
    ScenePresenter shared;
    RecordingSink a;
    RecordingSink b;
    a.set_presenter(&shared);
    b.set_presenter(&shared);
    REQUIRE(a.start(QStringLiteral("a"), QSize(k_canvas_w, k_canvas_h)));
    REQUIRE(b.start(QStringLiteral("b"), QSize(k_canvas_w, k_canvas_h)));

    a.present(seventhslide::scene::share_frame(make_frame("#ff0000", true, 500)));
    b.present(seventhslide::scene::share_frame(make_frame("#ff0000", true, 500)));

    // Same size, same letterbox: one composite serves both, so they are handed
    // the identical buffer rather than two renders of the same scene.
    REQUIRE(a.last_bits() != nullptr);
    REQUIRE(a.last_bits() == b.last_bits());

    SECTION("and they stay shared through a transition")
    {
        a.present(seventhslide::scene::share_frame(make_frame("#0000ff", true, 500)));
        b.present(seventhslide::scene::share_frame(make_frame("#0000ff", true, 500)));
        REQUIRE(shared.is_fading());
        a.set_fade_progress_for_test(0.5);
        b.set_fade_progress_for_test(0.5);
        REQUIRE(a.last_bits() == b.last_bits());
    }

    SECTION("a destination wanting a different letterbox gets its own")
    {
        // Keying one feed and not the other is a real configuration, and the
        // two genuinely differ in the bars, so they cannot share.
        b.keyed = true;
        b.present(seventhslide::scene::share_frame(make_frame("#00ff00", true, 500)));
        a.present(seventhslide::scene::share_frame(make_frame("#00ff00", true, 500)));
        REQUIRE(a.last_bits() != b.last_bits());
    }
}

TEST_CASE("the cached fade blend matches painting both sides live", "[render][offscreen][fade]")
{
    const SceneFrame outgoing = make_frame("#ff0000", true, 500);
    const SceneFrame incoming = make_frame("#0000ff", true, 500);

    seventhslide::render::ScenePresentation pres =
        seventhslide::render::ScenePresentation::still(incoming);
    pres.outgoing = &outgoing;

    for (const double progress : {0.0, 0.25, 0.5, 0.75, 1.0}) {
        pres.content_progress = progress;

        // Without scratch surfaces the compositor repaints both sides every
        // frame; with them it blends two cached bitmaps. The pictures must
        // agree, or the optimisation is changing what an audience sees.
        const QImage painted = seventhslide::render::render_scene_presentation_image(
            pres, k_canvas_w, k_canvas_h, QColor(Qt::black));

        seventhslide::render::SceneFadeLayers layers;
        seventhslide::render::ScenePresentation cached = pres;
        cached.fade_layers = &layers;
        const QImage blended = seventhslide::render::render_scene_presentation_image(
            cached, k_canvas_w, k_canvas_h, QColor(Qt::black));

        INFO("progress " << progress);
        REQUIRE(seventhslide::test::mean_abs_diff(painted, blended) < 1.5);
    }
}
