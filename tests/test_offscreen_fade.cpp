// Transitions on offscreen destinations (NDI, virtual camera, Blackmagic).
//
// These live on the OffscreenSink base class rather than on any one transport,
// because the fade is shared: fixing it for NDI fixes it for all three, and a
// test pinned to NdiSink would need a runtime that CI does not have.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "pixel_compare.hpp"
#include "recording_sink.hpp"
#include "scene_frame_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_wait.hpp"

#include <seventhslide/canvas/object.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/model/transition.hpp>
#include <seventhslide/render/offscreen_sink.hpp>
#include <seventhslide/render/image_painter.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/render/scene_compositor.hpp>
#include <seventhslide/scene/scene_builder.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <nlohmann/json.hpp>

#include <QColor>
#include <QElapsedTimer>
#include <QImage>
#include <QRect>
#include <QRgb>
#include <QSize>

#include <chrono>
#include <memory>

using seventhslide::model::RichLine;
using seventhslide::model::TextSpan;
using seventhslide::render::OffscreenSink;
using seventhslide::render::ScenePresenter;
using seventhslide::render::SourceFrames;
using seventhslide::scene::SceneFrame;
using seventhslide::scene::SceneMode;
using seventhslide::scene::SceneTextContent;
using seventhslide::scene::SceneTextLine;
using seventhslide::test::RecordingSink;
using seventhslide::test::sans_family;
using seventhslide::test::run_events_for;

namespace {

constexpr int k_canvas_w = 200;
constexpr int k_canvas_h = 100;

/// A sink already sending the test canvas at its own size.
struct StartedSink : private seventhslide::test::QtBootstrap, public RecordingSink {
    StartedSink() { REQUIRE(start(QStringLiteral("test"), QSize(k_canvas_w, k_canvas_h))); }
};

/// A frame whose only content is one big word in ``color``. Two frames that
/// differ just in colour paint the same glyphs in the same place, so a single
/// pixel tells us cleanly what is on screen.
[[nodiscard]] SceneFrame make_frame(const std::string& key,
                                    const std::string& color,
                                    bool enable_fade,
                                    int duration_ms,
                                    const std::string& background = "#000000")
{
    SceneFrame frame;
    frame.mode = SceneMode::Song;
    frame.transition_key = key;
    frame.canvas_width = k_canvas_w;
    frame.canvas_height = k_canvas_h;
    if (background == "transparent") {
        frame.background.type = seventhslide::layout::BackgroundType::Transparent;
    } else {
        frame.background.type = seventhslide::layout::BackgroundType::Color;
        frame.background.color = background;
    }
    frame.content_transition = seventhslide::model::transition_from_fade(enable_fade, duration_ms);

    SceneTextContent text;
    text.box.width = k_canvas_w;
    text.box.height = k_canvas_h;
    text.box.font_family = sans_family();
    text.box.font_size = 64;
    text.box.color = color;
    text.box.align = "center";
    text.box.valign = "middle";
    SceneTextLine line;
    line.runs = RichLine{TextSpan{"W", {}}};
    text.lines.push_back(std::move(line));
    frame.text = std::move(text);
    return frame;
}

/// ``frame`` showing video item ``source``: its pictures come by that key.
void show_video(SceneFrame& frame, const std::string& source = "content 1")
{
    frame.mode = SceneMode::Video;
    frame.video = seventhslide::scene::SceneVideoMedia{.source = source,
                                                       .url = "/static/videos/clip.mp4"};
}

/// ``image`` as video item ``source``'s latest picture.
[[nodiscard]] SourceFrames video_picture(const QImage& image,
                                         const std::string& source = "content 1")
{
    return {{source, {image, {}}}};
}

/// Where the glyph is: the pixel carrying the most of ``channel``.
struct Probe {
    int x = -1;
    int y = -1;
};

[[nodiscard]] Probe brightest(const QImage& img, int (*channel)(QRgb), QRect area = QRect())
{
    if (area.isNull()) {
        area = img.rect();
    }
    area = area.intersected(img.rect());
    Probe best;
    int best_value = 0;
    for (int y = area.top(); y <= area.bottom(); ++y) {
        for (int x = area.left(); x <= area.right(); ++x) {
            const int value = channel(img.pixel(x, y));
            if (value > best_value) {
                best_value = value;
                best.x = x;
                best.y = y;
            }
        }
    }
    return best;
}

int red_of(QRgb px) { return qRed(px); }
int blue_of(QRgb px) { return qBlue(px); }

/// Cut ``sink`` to red, fade it to blue over 300 ms on its keepalive tick
/// alone, and say how many pictures it delivered between the fade's first
/// and its last (none when the first came after the fade was over). The
/// fade takes its whole time.
[[nodiscard]] int pictures_mid_fade(RecordingSink& sink)
{
    sink.present(seventhslide::scene::share_frame(make_frame("song", "#ff0000", false, 300)));
    REQUIRE_FALSE(sink.is_fading());
    const int before = sink.changed_deliveries();
    QElapsedTimer fading_for;
    fading_for.start();
    sink.present(seventhslide::scene::share_frame(make_frame("song", "#0000ff", true, 300)));
    REQUIRE(sink.is_fading());
    REQUIRE(seventhslide::test::wait_until([&] { return !sink.is_fading(); },
                                           seventhslide::test::scaled(5000)));
    CHECK(fading_for.elapsed() >= 300);
    return sink.changed_deliveries() - before - 2;
}

}  // namespace

TEST_CASE("an offscreen sink cross-fades content instead of snapping", "[render][offscreen][fade]")
{
    StartedSink sink;

    sink.present(seventhslide::scene::share_frame(make_frame("song", "#ff0000", true, 500)));
    REQUIRE_FALSE(sink.is_fading());  // first present has nothing to fade from
    const QImage settled_red = sink.last();

    sink.present(seventhslide::scene::share_frame(make_frame("song", "#0000ff", true, 500)));
    REQUIRE(sink.is_fading());

    const Probe glyph = brightest(settled_red, red_of);
    REQUIRE(glyph.x >= 0);
    REQUIRE(qRed(settled_red.pixel(glyph.x, glyph.y)) > 120);

    sink.set_fade_progress_for_test(0.5);
    const QRgb mid = sink.last().pixel(glyph.x, glyph.y);

    // Half way through, the outgoing red and the incoming blue are both on
    // screen. Snapping would show one or the other, never both.
    REQUIRE(qRed(mid) > 30);
    REQUIRE(qBlue(mid) > 30);

    sink.set_fade_progress_for_test(1.0);
    REQUIRE_FALSE(sink.is_fading());
    const QRgb settled = sink.last().pixel(glyph.x, glyph.y);
    REQUIRE(qBlue(settled) > 120);
    REQUIRE(qRed(settled) < 30);
}

TEST_CASE("an offscreen sink fades a slide out to a blank and back", "[render][offscreen][fade]")
{
    StartedSink sink;

    sink.present(seventhslide::scene::share_frame(make_frame("song", "#ff0000", true, 500)));
    const Probe glyph = brightest(sink.last(), red_of);
    REQUIRE(glyph.x >= 0);

    auto blank = make_frame("song", "#ff0000", true, 500);
    seventhslide::scene::apply_scene_blank(blank);
    sink.present(seventhslide::scene::share_frame(blank));
    REQUIRE(sink.is_fading());
    // Half way out, the words are still there, fainter.
    sink.set_fade_progress_for_test(0.5);
    REQUIRE(qRed(sink.last().pixel(glyph.x, glyph.y)) > 30);
    sink.set_fade_progress_for_test(1.0);
    REQUIRE(qRed(sink.last().pixel(glyph.x, glyph.y)) < 30);

    sink.present(seventhslide::scene::share_frame(make_frame("song", "#ff0000", true, 500)));
    REQUIRE(sink.is_fading());
}

TEST_CASE("a background a blank takes goes and comes back with the content",
          "[render][offscreen][fade][transition]")
{
    // The content fades and the background theme cuts, on a keyed output, so
    // what is left once it has gone is nothing at all.
    seventhslide::test::ensure_qt_application();
    RecordingSink sink;
    sink.keyed = true;
    REQUIRE(sink.start(QStringLiteral("test"), QSize(k_canvas_w, k_canvas_h)));
    const auto shown = make_frame("song", "#ffffff", true, 500, "#ff0000");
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
    }
}

TEST_CASE("a background a blank is taking, asked back, has only as far to go as it had come",
          "[render][offscreen][fade][transition]")
{
    // A fade of a minute, asked back a hundredth of the way in: there at once
    // but for that hundredth, and whole long before the minute is up.
    StartedSink sink;
    const auto shown = make_frame("song", "#ffffff", true, 60'000, "#ff0000");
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
    auto covered = make_frame("below", "#00ff00", false, 0, "#00ff00");
    covered.stack_id = "main";
    auto shown = make_frame("song", "#ffffff", true, 500, "#ff0000");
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
        REQUIRE(sink.is_fading());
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
    REQUIRE(sink.is_fading());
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
        auto shown = make_frame("song", "#ffffff", true, 500);
        shown.content_transition.type = type;
        // A green square on the left and a red one on the right, which goes.
        for (const bool stays : {true, false}) {
            seventhslide::scene::SceneObject so;
            so.id = stays ? "te_kept" : "te_goes";
            so.ignores_blank = stays;
            so.transition = seventhslide::model::transition_from_fade(true, 500);
            auto& shape = so.object.emplace();
            shape.type = seventhslide::canvas::ObjectType::Shape;
            shape.x = stays ? 0 : k_canvas_w - 20;
            shape.y = 0;
            shape.w = 20;
            shape.h = 20;
            shape.fill.kind = seventhslide::canvas::FillKind::Solid;
            shape.fill.color = stays ? "#00ff00" : "#ff0000";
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
        REQUIRE(sink.is_fading());
        sink.set_fade_progress_for_test(0.5);
        CHECK(kept() == green);
        CHECK(qRed(going()) > 60);
        CHECK(qRed(going()) < 200);
        sink.set_fade_progress_for_test(1.0);
        CHECK(kept() == green);
        CHECK(qRed(going()) == 0);

        sink.present(seventhslide::scene::share_frame(shown));
        REQUIRE(sink.is_fading());
        sink.set_fade_progress_for_test(0.5);
        CHECK(kept() == green);
        CHECK(qRed(going()) < 200);
    }
}

TEST_CASE("an offscreen sink snaps when the theme asks for a cut", "[render][offscreen][fade]")
{
    StartedSink sink;

    SECTION("fade disabled")
    {
        sink.present(seventhslide::scene::share_frame(make_frame("song", "#ff0000", false, 500)));
        sink.present(seventhslide::scene::share_frame(make_frame("song", "#0000ff", false, 500)));
        REQUIRE_FALSE(sink.is_fading());
    }

    SECTION("zero duration")
    {
        sink.present(seventhslide::scene::share_frame(make_frame("song", "#ff0000", true, 0)));
        sink.present(seventhslide::scene::share_frame(make_frame("song", "#0000ff", true, 0)));
        REQUIRE_FALSE(sink.is_fading());
    }

    // Whatever the reason, the incoming frame is fully on screen right away.
    const Probe glyph = brightest(sink.last(), blue_of);
    REQUIRE(glyph.x >= 0);
    REQUIRE(qBlue(sink.last().pixel(glyph.x, glyph.y)) > 120);
}

TEST_CASE("the keepalive tick runs a fade to completion on the wall clock", "[render][offscreen][fade]")
{
    seventhslide::test::ensure_qt_application();

    auto sink = std::make_unique<RecordingSink>();
    REQUIRE(sink->start(QStringLiteral("test"), QSize(k_canvas_w, k_canvas_h)));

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
        sink = std::make_unique<RecordingSink>();
        REQUIRE(sink->start(QStringLiteral("test"), QSize(k_canvas_w, k_canvas_h)));
        mid_fade = pictures_mid_fade(*sink);
    }
    CHECK(mid_fade > 0);

    const Probe glyph = brightest(sink->last(), blue_of);
    REQUIRE(glyph.x >= 0);
    REQUIRE(qRed(sink->last().pixel(glyph.x, glyph.y)) < 30);
}

TEST_CASE("a settled offscreen sink keeps streaming without re-rendering", "[render][offscreen][fade]")
{
    StartedSink sink;
    sink.present(seventhslide::scene::share_frame(make_frame("song", "#ff0000", true, 500)));

    const int settled_changed = sink.changed_deliveries();
    const int settled_deliveries = sink.deliveries();

    // Receivers still get frames, but an unchanged picture must not re-encode:
    // that is what keeps a static slide cheap on a YUYV or UYVY transport.
    REQUIRE(seventhslide::test::wait_until(
        [&] { return sink.deliveries() >= settled_deliveries + 3; },
        seventhslide::test::scaled(5000)));
    REQUIRE(sink.changed_deliveries() == settled_changed);
}

TEST_CASE("an offscreen sink keeps its rate whatever each tick is late by", "[render][offscreen]")
{
    using namespace std::chrono_literals;
    using seventhslide::render::next_tick_due;
    const std::chrono::steady_clock::time_point start{1h};
    const std::chrono::nanoseconds period = 16683333ns;  // 59.94 a second

    // A timer takes whole milliseconds, and the window's thread is busy now
    // and then: each tick comes up to 9 ms late.
    auto due = start;
    constexpr int k_ticks = 60000;
    for (int i = 0; i < k_ticks; ++i) {
        due = next_tick_due(due, period, due + std::chrono::microseconds(i % 10 * 1000));
    }
    CHECK(due == start + k_ticks * period);
}

TEST_CASE("offscreen sinks of one rate tick together, whenever each started", "[render][offscreen]")
{
    using namespace std::chrono_literals;
    using seventhslide::render::next_beat;
    using seventhslide::render::next_tick_due;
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

        // On time, it keeps to the beat.
        CHECK(next_tick_due(tick, every, tick + 3ms) == tick + every);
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
    sink.present(seventhslide::scene::share_frame(make_frame("song", "#ff0000", true, 500)));

    const int settled_changed = sink.changed_deliveries();
    sink.present(seventhslide::scene::share_frame(make_frame("song", "#ff0000", true, 500)));
    REQUIRE_FALSE(sink.is_fading());
    REQUIRE(sink.changed_deliveries() == settled_changed);
}

TEST_CASE("republishing the same video frame is not a new picture", "[render][offscreen][video]")
{
    seventhslide::test::ensure_qt_application();

    // A player hands back the frame it is holding while the clip has not
    // advanced, and callers poll faster than most files change frames. If that
    // repeat counted as a new presentation, every destination would re-encode
    // pixels it has already sent.
    ScenePresenter presenter;
    SceneFrame showing = make_frame("video", "#ff0000", false, 0);
    show_video(showing);
    presenter.present(seventhslide::scene::share_frame(showing));
    QImage a(k_canvas_w, k_canvas_h, QImage::Format_ARGB32_Premultiplied);
    a.fill(Qt::red);

    const auto start = presenter.revision();
    presenter.set_source_frames(video_picture(a));
    const auto after_first = presenter.revision();
    REQUIRE(after_first > start);

    SECTION("the same image again does not move the revision")
    {
        presenter.set_source_frames(video_picture(a));
        presenter.set_source_frames(video_picture(a));
        REQUIRE(presenter.revision() == after_first);
    }

    SECTION("a shallow copy is the same pixels, so it does not move it either")
    {
        QImage shared = a;  // implicit sharing: the data mpv would hand back
        presenter.set_source_frames(video_picture(shared));
        REQUIRE(presenter.revision() == after_first);
    }

    SECTION("a genuinely new frame does move it")
    {
        QImage b(k_canvas_w, k_canvas_h, QImage::Format_ARGB32_Premultiplied);
        b.fill(Qt::blue);
        presenter.set_source_frames(video_picture(b));
        REQUIRE(presenter.revision() > after_first);
    }

    SECTION("the background video frame follows the same rule")
    {
        // On a moving background, which is what paints it.
        showing.background.type = seventhslide::layout::BackgroundType::Video;
        presenter.present(seventhslide::scene::share_frame(showing));
        const auto before = presenter.revision();
        presenter.set_background_video_frame(a);
        const auto bumped = presenter.revision();
        REQUIRE(bumped > before);
        presenter.set_background_video_frame(a);
        REQUIRE(presenter.revision() == bumped);
    }
}

TEST_CASE("a frozen output holds its video frame on every destination", "[render][offscreen][freeze]")
{
    seventhslide::test::ensure_qt_application();

    ScenePresenter presenter;
    SceneFrame frame = make_frame("song", "#ff0000", false, 0);
    show_video(frame);
    frame.is_frozen = true;
    presenter.present(seventhslide::scene::share_frame(frame));

    QImage video(4, 4, QImage::Format_ARGB32_Premultiplied);
    video.fill(Qt::green);
    const auto frozen_revision = presenter.revision();
    presenter.set_source_frames(video_picture(video));
    presenter.set_background_video_frame(video);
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
    seventhslide::test::ensure_qt_application();
    using seventhslide::layout::BackgroundType;

    ScenePresenter presenter;
    const auto show = [&](const std::string& key, const std::string& background, bool fade) {
        auto frame = make_frame(key, "#ffffff", false, 0, background);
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
    QImage picture(4, 4, QImage::Format_ARGB32_Premultiplied);
    picture.fill(Qt::blue);

    show("song", "a.mp4", false);
    presenter.set_background_video_frame(picture);
    REQUIRE(corner() == QColor(Qt::blue));

    // Stopped, then the frame without it: again with each frame after.
    presenter.set_background_video_frame({});
    show("song", "#ff0000", true);
    presenter.set_fade_progress_for_test(0.0);
    CHECK(corner() == QColor(Qt::blue));
    presenter.set_background_video_frame({});
    show("next slide", "#ff0000", true);
    presenter.set_fade_progress_for_test(0.0);
    CHECK(corner() == QColor(Qt::blue));

    // Over, it is gone: another video shows its color until it has a picture.
    presenter.set_fade_progress_for_test(1.0);
    CHECK(corner() == QColor(Qt::red));
    show("song", "b.mp4", false);
    CHECK(corner() == QColor(Qt::green));

    // Nor is it shown as a video whose file is missing.
    presenter.set_background_video_frame(picture);
    REQUIRE(corner() == QColor(Qt::blue));
    presenter.set_background_video_frame({});
    show("song", "missing.mp4", true);
    presenter.set_fade_progress_for_test(0.5);
    CHECK(corner().blue() < 30);
}

TEST_CASE("a frozen stack holds its own video, not the others'", "[render][offscreen][freeze]")
{
    seventhslide::test::ensure_qt_application();

    QImage green(4, 4, QImage::Format_ARGB32_Premultiplied);
    green.fill(Qt::green);
    QImage blue(4, 4, QImage::Format_ARGB32_Premultiplied);
    blue.fill(Qt::blue);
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
    SceneFrame video = make_frame("video", "#ff0000", false, 0);
    in_half(video, "content 1", 0);
    SceneFrame third = make_frame("third", "#ff0000", false, 0, "transparent");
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
    SceneFrame held = make_frame("video", "#ff0000", false, 0);
    in_half(held, "content 1", 0);
    SceneFrame over = make_frame("over", "#ff0000", false, 0, "transparent");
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
    seventhslide::test::ensure_qt_application();
    using seventhslide::layout::BackgroundType;

    ScenePresenter presenter;
    SceneFrame frame = make_frame("song", "#ff0000", false, 0);
    frame.background.type = BackgroundType::Color;
    presenter.present(seventhslide::scene::share_frame(frame));

    QImage clip(4, 4, QImage::Format_ARGB32_Premultiplied);
    clip.fill(Qt::green);
    QImage motion(4, 4, QImage::Format_ARGB32_Premultiplied);
    motion.fill(Qt::blue);

    // A song on a plain background paints neither, however they tick.
    const auto still = presenter.revision();
    presenter.set_source_frames(video_picture(clip));
    presenter.set_background_video_frame(motion);
    REQUIRE(presenter.revision() == still);
    // Nor its end.
    presenter.set_background_video_frame({});
    presenter.present(seventhslide::scene::share_frame(frame));
    REQUIRE(presenter.revision() == still);

    // Showing the clip, its next picture moves it, and the background's does not.
    show_video(frame);
    presenter.present(seventhslide::scene::share_frame(frame));
    auto before = presenter.revision();
    clip = clip.copy();
    presenter.set_source_frames(video_picture(clip));
    REQUIRE(presenter.revision() > before);
    before = presenter.revision();
    motion = motion.copy();
    presenter.set_background_video_frame(motion);
    REQUIRE(presenter.revision() == before);

    // Another stack's video, which this output does not show, does not move it.
    before = presenter.revision();
    presenter.set_source_frames({{"content 1", {clip, {}}}, {"content 2", {motion, {}}}});
    REQUIRE(presenter.revision() == before);

    // A song on the moving background: the other way round.
    frame.mode = SceneMode::Song;
    frame.video.reset();
    frame.background.type = BackgroundType::Video;
    presenter.present(seventhslide::scene::share_frame(frame));
    before = presenter.revision();
    motion = motion.copy();
    presenter.set_background_video_frame(motion);
    REQUIRE(presenter.revision() > before);
    before = presenter.revision();
    clip = clip.copy();
    presenter.set_source_frames(video_picture(clip));
    REQUIRE(presenter.revision() == before);
}

TEST_CASE("a repeat video frame does not re-deliver to a destination", "[render][offscreen][video]")
{
    StartedSink sink;
    SceneFrame showing = make_frame("video", "#ff0000", false, 0);
    show_video(showing);
    sink.present(seventhslide::scene::share_frame(showing));

    QImage frame(k_canvas_w, k_canvas_h, QImage::Format_ARGB32_Premultiplied);
    frame.fill(Qt::green);
    sink.set_source_frames(video_picture(frame));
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
        sink.set_source_frames(video_picture(frame));
        run_events_for(40);
    }
    REQUIRE(seventhslide::test::wait_until([&] { return sink.deliveries() > deliveries_before; }, 5000));
    REQUIRE(sink.changed_deliveries() == changed_after_first);

    // ...and the clip advancing is still seen.
    QImage next(k_canvas_w, k_canvas_h, QImage::Format_ARGB32_Premultiplied);
    next.fill(Qt::blue);
    sink.set_source_frames(video_picture(next));
    REQUIRE(seventhslide::test::wait_until([&] { return shows(0, 0, 255); }, 5000));
    CHECK(sink.changed_deliveries() > changed_after_first);
}

TEST_CASE("destinations sharing an output are given a video frame once", "[render][offscreen][video]")
{
    seventhslide::test::ensure_qt_application();

    // OutputWindowHost pushes per presenter, not per sink. Even if it did not,
    // the presenter must not count the second push as a new picture.
    ScenePresenter shared;
    SceneFrame showing = make_frame("video", "#ff0000", false, 0);
    show_video(showing);
    shared.present(seventhslide::scene::share_frame(showing));
    RecordingSink a;
    RecordingSink b;
    a.set_presenter(&shared);
    b.set_presenter(&shared);
    REQUIRE(a.start(QStringLiteral("a"), QSize(k_canvas_w, k_canvas_h)));
    REQUIRE(b.start(QStringLiteral("b"), QSize(k_canvas_w, k_canvas_h)));

    QImage frame(k_canvas_w, k_canvas_h, QImage::Format_ARGB32_Premultiplied);
    frame.fill(Qt::green);

    const auto before = shared.revision();
    a.set_source_frames(video_picture(frame));
    b.set_source_frames(video_picture(frame));
    REQUIRE(shared.revision() == before + 1);
}

TEST_CASE("a keyed offscreen sink cross-fades over a transparent letterbox", "[render][offscreen][fade][ndi]")
{
    seventhslide::test::ensure_qt_application();

    RecordingSink sink;
    sink.keyed = true;
    // A canvas narrower than the output leaves real letterbox bars to key.
    REQUIRE(sink.start(QStringLiteral("test"), QSize(k_canvas_w * 2, k_canvas_h)));

    sink.present(seventhslide::scene::share_frame(make_frame("song", "#ff0000", true, 500, "transparent")));
    sink.present(seventhslide::scene::share_frame(make_frame("song", "#0000ff", true, 500, "transparent")));
    REQUIRE(sink.is_fading());
    sink.set_fade_progress_for_test(0.5);

    // The bars stay fully transparent mid-fade - a switcher keys them out.
    REQUIRE(qAlpha(sink.last().pixel(1, k_canvas_h / 2)) == 0);

    // And the glyph itself blends without picking up a dark fringe from the
    // letterbox: premultiplied compositing, not straight-alpha over black.
    const Probe glyph = brightest(sink.last(), red_of);
    REQUIRE(glyph.x >= 0);
    const QRgb mid = sink.last().pixel(glyph.x, glyph.y);
    REQUIRE(qAlpha(mid) > 0);
    REQUIRE(qRed(mid) > 30);
    REQUIRE(qBlue(mid) > 30);
}

TEST_CASE("a keyed offscreen sink says when nothing in its picture is see-through",
          "[render][offscreen][ndi]")
{
    seventhslide::test::ensure_qt_application();

    RecordingSink sink;
    sink.keyed = true;
    int changes = 0;
    QObject::connect(&sink, &OffscreenSink::statusChanged, [&changes] { ++changes; });
    REQUIRE(sink.start(QStringLiteral("test"), QSize(k_canvas_w, k_canvas_h)));

    // Words over a transparent background key over the program.
    sink.present(seventhslide::scene::share_frame(make_frame("a", "#ffffff", false, 0, "transparent")));
    sink.settle();
    CHECK_FALSE(sink.solid_key());
    CHECK(changes == 0);
    // Over an opaque one, keyed, they cover all of it.
    sink.present(seventhslide::scene::share_frame(make_frame("b", "#ffffff", false, 0, "#000000")));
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
    RecordingSink plain;
    REQUIRE(plain.start(QStringLiteral("test"), QSize(k_canvas_w, k_canvas_h)));
    plain.present(seventhslide::scene::share_frame(make_frame("b", "#ffffff", false, 0, "#000000")));
    plain.settle();
    CHECK_FALSE(plain.solid_key());
}

TEST_CASE("an offscreen sink dissolves the background independently", "[render][offscreen][fade][transition]")
{
    StartedSink sink;

    auto with_bg_fade = [](SceneFrame frame) {
        frame.background_transition = seventhslide::model::transition_from_fade(true, 500);
        return frame;
    };

    // Same content and key, different background: only the background moves.
    sink.present(seventhslide::scene::share_frame(with_bg_fade(make_frame("song", "#ffffff", false, 0, "#ff0000"))));
    sink.present(seventhslide::scene::share_frame(with_bg_fade(make_frame("song", "#ffffff", false, 0, "#0000ff"))));
    REQUIRE(sink.is_fading());

    sink.set_fade_progress_for_test(0.5);
    // Sample a corner, away from the glyph in the middle.
    const QRgb corner = sink.last().pixel(2, 2);
    REQUIRE(qRed(corner) > 30);
    REQUIRE(qBlue(corner) > 30);

    sink.set_fade_progress_for_test(1.0);
    REQUIRE_FALSE(sink.is_fading());
    const QRgb settled = sink.last().pixel(2, 2);
    REQUIRE(qBlue(settled) > 120);
    REQUIRE(qRed(settled) < 30);
}

TEST_CASE("destinations sharing an output composite the scene once", "[render][offscreen][fade]")
{
    seventhslide::test::ensure_qt_application();

    // What OutputWindowHost does for every offscreen destination of one output.
    ScenePresenter shared;
    RecordingSink a;
    RecordingSink b;
    a.set_presenter(&shared);
    b.set_presenter(&shared);
    REQUIRE(a.start(QStringLiteral("a"), QSize(k_canvas_w, k_canvas_h)));
    REQUIRE(b.start(QStringLiteral("b"), QSize(k_canvas_w, k_canvas_h)));

    a.present(seventhslide::scene::share_frame(make_frame("song", "#ff0000", true, 500)));
    b.present(seventhslide::scene::share_frame(make_frame("song", "#ff0000", true, 500)));

    // Same size, same letterbox: one composite serves both, so they are handed
    // the identical buffer rather than two renders of the same scene.
    REQUIRE(a.last_bits() != nullptr);
    REQUIRE(a.last_bits() == b.last_bits());

    SECTION("and they stay shared through a transition")
    {
        a.present(seventhslide::scene::share_frame(make_frame("song", "#0000ff", true, 500)));
        b.present(seventhslide::scene::share_frame(make_frame("song", "#0000ff", true, 500)));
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
        b.present(seventhslide::scene::share_frame(make_frame("song", "#00ff00", true, 500)));
        a.present(seventhslide::scene::share_frame(make_frame("song", "#00ff00", true, 500)));
        REQUIRE(a.last_bits() != b.last_bits());
    }
}

TEST_CASE("a standalone offscreen sink still composites for itself", "[render][offscreen][fade]")
{
    seventhslide::test::ensure_qt_application();

    RecordingSink a;
    RecordingSink b;
    REQUIRE(a.start(QStringLiteral("a"), QSize(k_canvas_w, k_canvas_h)));
    REQUIRE(b.start(QStringLiteral("b"), QSize(k_canvas_w, k_canvas_h)));

    a.present(seventhslide::scene::share_frame(make_frame("song", "#ff0000", true, 500)));
    b.present(seventhslide::scene::share_frame(make_frame("song", "#ff0000", true, 500)));

    // No shared presenter: each owns its own presentation and its own buffer.
    REQUIRE(a.last_bits() != nullptr);
    REQUIRE(b.last_bits() != nullptr);
    REQUIRE(a.last_bits() != b.last_bits());
}

TEST_CASE("the cached fade blend matches painting both sides live", "[render][offscreen][fade]")
{
    seventhslide::test::ensure_qt_application();

    // Real themed frames carry objects with stable ids, which transition one at
    // a time and so cannot be flattened into the cached layers. Cover both that
    // path and the flat one, since they cache different things.
    const auto with_object = [](SceneFrame frame, const std::string& colour) {
        seventhslide::layout::OverlayBox box;
        box.x = 10;
        box.y = 10;
        box.w = 80;
        box.h = 40;
        box.font_family = sans_family();
        box.font_size = 24;
        box.font_color = colour;
        box.id = "element";
        seventhslide::scene::SceneObject object{.z = 5, .id = "element", .text = std::move(box)};
        frame.objects.push_back(std::move(object));
        return frame;
    };

    const bool per_object = GENERATE(false, true);
    CAPTURE(per_object);

    const SceneFrame outgoing = per_object
        ? with_object(make_frame("song", "#ff0000", true, 500), "#ff0000")
        : make_frame("song", "#ff0000", true, 500);
    const SceneFrame incoming = per_object
        ? with_object(make_frame("song", "#0000ff", true, 500), "#0000ff")
        : make_frame("song", "#0000ff", true, 500);
    REQUIRE(seventhslide::render::scene_objects_have_ids(incoming) == per_object);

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
