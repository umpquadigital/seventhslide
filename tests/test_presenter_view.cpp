// The output window's view (PresenterView): it sleeps while nothing moves on
// its presenter, wakes for each change, and after each comes to show what the
// presenter composites (its own surface, at the view's size).

#include <catch2/catch_test_macros.hpp>

#include "pixel_compare.hpp"
#include "scene_frame_helpers.hpp"
#include "scene_object_helpers.hpp"
#include "test_wait.hpp"
#include "view_wake_count.hpp"

#include <seventhslide/freeform/document.hpp>
#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/render/output_window.hpp>
#include <seventhslide/render/presenter_view.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/scene/scene_frame.hpp>
#include <seventhslide/scene/text_metrics.hpp>
#include <seventhslide/session/session.hpp>

#include <QCoreApplication>
#include <QImage>
#include <QPainter>
#include <QQuickWindow>
#include <QRect>

#include <memory>
#include <string>
#include <utility>

using seventhslide::render::PresenterView;
using seventhslide::render::ScenePresenter;
using seventhslide::scene::SceneFrame;
using seventhslide::scene::SceneMode;
using seventhslide::test::plain_frame;
using seventhslide::test::solid_image;
using seventhslide::test::wait_until;

namespace {

constexpr int k_view_w = 320;
constexpr int k_view_h = 180;

/// A canvas the view's shape, in ``background``, with a square of ``ink`` in
/// its middle.
[[nodiscard]] SceneFrame still(const std::string& background, const std::string& ink = "#ffffff")
{
    auto frame = plain_frame(SceneMode::Song, k_view_w, k_view_h, background);
    auto shape = seventhslide::test::placed(seventhslide::canvas::ObjectType::Shape, 120, 50, 80, 80);
    shape.fill.color = ink;
    frame.objects.push_back({.object = std::move(shape)});
    return frame;
}

/// A view on its presenter, in a window of its own.
struct Shown {
    ScenePresenter presenter;
    QQuickWindow window;
    PresenterView* view = nullptr;
    QColor letterbox{Qt::black};

    Shown()
    {
        window.resize(k_view_w, k_view_h);
        window.setColor(Qt::magenta);  // never shown, unless the view misses its corner
        view = new PresenterView(window.contentItem());
        view->setSize(QSizeF(k_view_w, k_view_h));
        view->set_presenter(&presenter);
        window.show();
    }
    ~Shown() { view->set_presenter(nullptr); }

    void resize(int w, int h)
    {
        window.resize(w, h);
        view->setSize(QSizeF(w, h));
    }

    void set_letterbox(const QColor& color)
    {
        letterbox = color;
        view->set_letterbox(color);
    }

    [[nodiscard]] static QImage shown(QQuickWindow& w)
    {
        return w.grabWindow().convertToFormat(QImage::Format_RGB32);
    }

    /// What the presenter shows now, at the view's size, of the view's part,
    /// over the window's colour as the window draws it.
    [[nodiscard]] QImage composite()
    {
        const QImage picture = presenter.surface(view->pixel_size(), letterbox, view->view());
        QImage over = solid_image(picture.size(), window.color(), QImage::Format_RGB32);
        QPainter painter(&over);
        painter.drawImage(0, 0, picture);
        return over;
    }

    /// ``w`` comes to show what the presenter does now.
    [[nodiscard]] bool shows_it(QQuickWindow& w)
    {
        return wait_until([&] { return seventhslide::test::mean_abs_diff(shown(w), composite()) < 0.5; });
    }
    [[nodiscard]] bool shows_it() { return shows_it(window); }
};

/// The centre's colour in ``window``.
[[nodiscard]] QRgb centre(QQuickWindow& window)
{
    const QImage shown = Shown::shown(window);
    return shown.pixel(shown.width() / 2, shown.height() / 2);
}

}  // namespace

TEST_CASE("An output view with nothing moving stops waking, and wakes for a change",
          "[render][window][view]")
{
    Shown out;
    out.presenter.present(seventhslide::scene::share_frame(still("#2040a0")));
    REQUIRE(out.shows_it());

    REQUIRE(wait_until([&] { return !out.view->is_ticking(); }));
    {
        const seventhslide::test::WakeCount wakes({out.view});
        seventhslide::test::run_events_for(150);  // over four steps
        CHECK(wakes.wakes == 0);
    }

    // A change wakes it at the first pass of the window's thread: no tick
    // there, as nothing ticks.
    out.presenter.present(seventhslide::scene::share_frame(still("#a02020")));
    QCoreApplication::sendPostedEvents(out.view);
    CHECK(out.view->is_ticking());
    REQUIRE(out.shows_it());
    CHECK(qRed(centre(out.window)) > 200);  // the square, white
    REQUIRE(wait_until([&] { return !out.view->is_ticking(); }));
}

TEST_CASE("An output view moves words that scroll, and sleeps once they are through",
          "[render][window][view][scroll]")
{
    Shown out;
    auto frame = still("#2040a0");
    auto& words = frame.objects.emplace_back().text.emplace();
    words.w = k_view_w;
    words.h = 40;
    words.id = "ticker";
    words.lines = {{{"Hello", {}}}};
    words.scroll = {.on = true, .speed = 200, .repeat = false};
    seventhslide::layout::ApproxTextMeasurer measurer;
    seventhslide::scene::lay_out_frame_text(frame, measurer);
    out.presenter.present(seventhslide::scene::share_frame(std::move(frame)));
    const auto painted = out.presenter.composites_painted_for_test();
    REQUIRE(wait_until([&] { return out.presenter.composites_painted_for_test() > painted + 3; }));
    REQUIRE(wait_until([&] { return !out.presenter.is_moving(); }));
    REQUIRE(wait_until([&] { return !out.view->is_ticking(); }));
    CHECK(out.shows_it());
}

TEST_CASE("An output view shows each change as its presenter composites it", "[render][window][view]")
{
    Shown out;
    out.presenter.present(seventhslide::scene::share_frame(still("#2040a0")));
    REQUIRE(out.shows_it());
    REQUIRE(wait_until([&] { return !out.view->is_ticking(); }));

    SECTION("a theme change: another look, a canvas of another shape, and its bars")
    {
        SceneFrame square = still("#c08000", "#4000ff");
        square.canvas_width = 200;
        square.canvas_height = 200;
        out.presenter.present(seventhslide::scene::share_frame(square));
        out.set_letterbox(QColor(0xc0, 0x80, 0x00));
        REQUIRE(out.shows_it());
    }

    SECTION("a part of the output, with a soft edge, between bars")
    {
        const QImage whole = out.composite();
        const seventhslide::render::OutputView part{
            .region = {.left = 0.25, .right = 0.75}, .blend = {.left = 0.05}};
        // Black behind, as an output window is: a soft edge fades to it.
        out.window.setColor(Qt::black);
        out.view->set_view(part);
        REQUIRE(out.shows_it());
        CHECK(seventhslide::test::mean_abs_diff(Shown::shown(out.window), whole) > 1.0);
    }

    SECTION("another part chosen while the first one's picture is still being made")
    {
        // The worker hands its picture back through the event loop, so the
        // left half's is not here before the right half is asked for.
        out.view->set_view({.region = {.right = 0.5}});
        out.view->set_view({.region = {.left = 0.5}});
        REQUIRE(out.shows_it());
        REQUIRE(wait_until([&] { return !out.view->is_ticking(); }));
        CHECK(out.shows_it());
    }

    SECTION("a fade, step by step")
    {
        SceneFrame next = still("#a02020", "#000000");
        next.background_transition = seventhslide::model::transition_from_fade(true, 400);
        next.content_transition = seventhslide::model::transition_from_fade(true, 400);
        out.presenter.present(seventhslide::scene::share_frame(next));
        REQUIRE(out.presenter.is_fading());
        for (const double t : {0.25, 0.5, 0.75, 1.0}) {
            out.presenter.set_fade_progress_for_test(t);
            INFO("at " << t);
            REQUIRE(out.shows_it());
        }
    }

    SECTION("a fade on its own clock, which only the view moves")
    {
        SceneFrame next = still("#a02020", "#a02020");
        next.background_transition = seventhslide::model::transition_from_fade(true, 1000);
        next.content_transition = seventhslide::model::transition_from_fade(true, 1000);
        out.presenter.present(seventhslide::scene::share_frame(next));
        REQUIRE(out.presenter.is_fading());
        // Part way: some red and some blue, from blue to red.
        const bool between = wait_until([&] {
            const QRgb at = Shown::shown(out.window).pixel(10, 10);
            return qRed(at) > 0x30 && qRed(at) < 0x90 && qBlue(at) > 0x30 && qBlue(at) < 0x90;
        });
        CHECK(between);
        REQUIRE(wait_until([&] { return !out.presenter.is_fading(); }));
        REQUIRE(out.shows_it());
        CHECK(seventhslide::test::nearly_rgb(centre(out.window), 0xa0, 0x20, 0x20));
        REQUIRE(wait_until([&] { return !out.view->is_ticking(); }));
    }

    SECTION("a clock, re-presented every second as the session does")
    {
        SceneFrame clocked = still("#000000");
        seventhslide::scene::SceneObject clock;
        clock.object = seventhslide::test::scene_clock();
        clock.object->w = k_view_w;
        clock.object->h = k_view_h;
        clock.object->font_size = 60;
        clock.object->font_color = "#ffffff";
        clock.object->clock_seconds = true;
        clocked.objects.push_back(std::move(clock));
        const auto shared = seventhslide::scene::share_frame(clocked);
        out.presenter.present(shared);
        REQUIRE(out.shows_it());
        const QImage first = Shown::shown(out.window);
        // The next second's text, from presenting the same frame.
        REQUIRE(wait_until([&] {
            out.presenter.present(shared);
            return Shown::shown(out.window) != first;
        }));
        REQUIRE(wait_until([&] {
            out.presenter.present(shared);
            return Shown::shown(out.window) == out.composite();
        }));
    }

    SECTION("a video's pictures")
    {
        SceneFrame video = still("#000000");
        video.mode = SceneMode::Video;
        video.objects.clear();
        video.video = seventhslide::scene::SceneVideoMedia{.source = "content 1",
                                                           .url = "/static/videos/clip.mp4"};
        out.presenter.present(seventhslide::scene::share_frame(video));
        for (const QColor color : {QColor(Qt::red), QColor(Qt::green), QColor(Qt::blue)}) {
            QImage picture = solid_image({k_view_w, k_view_h}, color);
            out.presenter.set_source_frames({{"content 1", {picture, {}}}});
            INFO("picture " << color.name().toStdString());
            REQUIRE(out.shows_it());
            CHECK(seventhslide::test::nearly_rgb(centre(out.window), color.red(), color.green(),
                                                 color.blue()));
        }
    }

    SECTION("a background video's pictures")
    {
        SceneFrame moving = still("#000000");
        moving.background.type = seventhslide::layout::BackgroundType::Video;
        moving.background.video = "/static/videos/motion.mp4";
        out.presenter.present(seventhslide::scene::share_frame(moving));
        for (const QColor color : {QColor(Qt::yellow), QColor(Qt::cyan)}) {
            QImage picture = solid_image({k_view_w, k_view_h}, color, QImage::Format_RGB32);
            out.presenter.set_source_frames(
                {{seventhslide::scene::background_video_key(moving.background.video), {picture, {}}}});
            REQUIRE(out.shows_it());
            const QRgb corner = Shown::shown(out.window).pixel(10, 10);
            CHECK(seventhslide::test::nearly_rgb(corner, color.red(), color.green(), color.blue()));
        }
    }

    SECTION("a resize")
    {
        out.resize(200, 150);
        REQUIRE(out.shows_it());
        CHECK(Shown::shown(out.window).size() == QSize(200, 150));
    }
}

TEST_CASE("An output's window at 60 steps a transition for each frame of a 60 Hz screen",
          "[render][window][view][fade][frame-rate]")
{
    using seventhslide::render::frame_period;
    ScenePresenter presenter;
    seventhslide::render::OutputWindow window(
        QStringLiteral("out-main"), QStringLiteral("Main"), QRect(0, 0, k_view_w, k_view_h),
        QStringLiteral("window"));
    window.set_presenter(&presenter);
    CHECK(presenter.grid() == frame_period(30));
    window.set_frame_rate(60);
    CHECK(window.period() == frame_period(60));
    CHECK(presenter.grid() == frame_period(60));
    window.set_presenter(nullptr);
}

TEST_CASE("An output view plays a slide's builds", "[render][window][view][builds]")
{
    seventhslide::layout::ApproxTextMeasurer measurer;
    seventhslide::session::Session session(measurer);
    seventhslide::model::OutputConfig main{.id = "out-main", .name = "Main"};
    session.set_outputs({main});
    // A red box that fades in on a click, over a second after 100 ms: long
    // enough to be seen part way on a slow renderer.
    auto doc = seventhslide::freeform::make_document("Builds", {"out-main"});
    auto box = seventhslide::test::placed<seventhslide::freeform::Object>(
        seventhslide::canvas::ObjectType::Shape, 0, 0, 1920, 1080, "box");
    box.fill.color = "#ff0000";
    const seventhslide::canvas::Animation fade{.order = 1,
                                               .effect = seventhslide::canvas::AnimationEffect::Fade,
                                               .trigger = seventhslide::canvas::AnimationTrigger::OnClick,
                                               .duration_ms = 1000,
                                               .delay_ms = 100};
    box.animations = {fade};
    doc.decks[0].slides[0].objects = {box};
    seventhslide::session::LiveFreeformContent live;
    live.document = doc;
    session.play_freeform(std::move(live));

    Shown out;
    out.presenter.present(seventhslide::scene::share_frame(session.scene_frames().front()));
    REQUIRE(out.shows_it());
    CHECK(qRed(centre(out.window)) < 30);
    REQUIRE(session.focused_stack().program.next_slide());
    out.presenter.present(seventhslide::scene::share_frame(session.scene_frames().front()));
    REQUIRE(out.presenter.is_fading());

    const bool part_way = wait_until([&] {
        const int red = qRed(centre(out.window));
        return red > 40 && red < 220;
    });
    CHECK(part_way);
    REQUIRE(wait_until([&] { return !out.presenter.is_fading(); }));
    REQUIRE(out.shows_it());
    CHECK(qRed(centre(out.window)) > 230);
    REQUIRE(wait_until([&] { return !out.view->is_ticking(); }));
}

TEST_CASE("An output view moved to another window shows its picture there", "[render][window][view]")
{
    Shown out;
    out.presenter.present(seventhslide::scene::share_frame(still("#2040a0")));
    REQUIRE(out.shows_it());
    REQUIRE(wait_until([&] { return !out.view->is_ticking(); }));

    // Its nodes stay with the window it leaves: in the other it asks for its
    // picture again, though the presentation has not changed.
    QQuickWindow other;
    other.resize(k_view_w, k_view_h);
    other.setColor(Qt::magenta);
    other.show();
    out.view->setParentItem(other.contentItem());
    REQUIRE(out.shows_it(other));
    CHECK(qRed(centre(other)) > 200);  // the square, white
    REQUIRE(wait_until([&] { return !out.view->is_ticking(); }));

    out.view->setParentItem(out.window.contentItem());
    REQUIRE(out.shows_it());
    CHECK(qRed(centre(out.window)) > 200);
}

TEST_CASE("An output view asks for its picture again once its window's graphics are lost",
          "[render][window][view]")
{
    Shown out;
    out.presenter.present(seventhslide::scene::share_frame(still("#2040a0")));
    REQUIRE(out.shows_it());
    REQUIRE(wait_until([&] { return !out.view->is_ticking(); }));

    emit out.window.sceneGraphInvalidated();
    QCoreApplication::sendPostedEvents(out.view);
    CHECK(out.view->is_ticking());
}

TEST_CASE("An output view lets go of a presenter that has gone", "[render][window][view]")
{
    QQuickWindow window;
    window.resize(k_view_w, k_view_h);
    auto* view = new PresenterView(window.contentItem());
    view->setSize(QSizeF(k_view_w, k_view_h));
    view->set_letterbox(QColor(0x00, 0xa0, 0x00));
    window.show();
    {
        ScenePresenter other;
        auto gone = std::make_unique<ScenePresenter>();
        view->set_presenter(gone.get());
        view->set_presenter(&other);
        view->set_presenter(gone.get());
        gone->present(seventhslide::scene::share_frame(still("#2040a0")));
        REQUIRE(wait_until([&] { return qBlue(Shown::shown(window).pixel(10, 10)) > 0x80; }));
        REQUIRE(wait_until([&] { return !view->is_ticking(); }));

        // Asleep, it looks at the presenter only when woken, so once the
        // presenter has gone it is never woken and asks nothing of it (which
        // ASan would catch).
        gone.reset();
        {
            const seventhslide::test::WakeCount wakes({view});
            seventhslide::test::run_events_for(150);
            CHECK(wakes.wakes == 0);
        }
        CHECK_FALSE(view->is_ticking());
        // The previews' items let go once the presenter has gone (its owner's
        // destroyed signal).
        view->set_presenter(nullptr);
    }
    CHECK(view->presenter() == nullptr);
    // With none, the letterbox, and asleep.
    REQUIRE(wait_until([&] { return seventhslide::test::nearly_rgb(centre(window), 0x00, 0xa0, 0x00); }));
    REQUIRE(wait_until([&] { return !view->is_ticking(); }));
}

TEST_CASE("An output view turns its picture as a sink's is turned", "[render][window][view][rotation]")
{
    Shown out;
    // Nothing alike in it whichever way it is turned.
    auto frame = still("#2040a0");
    auto corner = seventhslide::test::placed(seventhslide::canvas::ObjectType::Shape, 0, 0, 60, 30);
    corner.fill.color = "#ff0000";
    frame.objects.push_back({.object = std::move(corner)});
    out.presenter.present(seventhslide::scene::share_frame(frame));
    REQUIRE(out.shows_it());
    for (const int degrees : {90, 180, 270, 0}) {
        CAPTURE(degrees);
        out.view->set_view({.rotation = degrees});
        CHECK(out.shows_it());
    }
    // On a window its own shape on its side, the red corner is at the top right.
    out.resize(k_view_h, k_view_w);
    out.view->set_view({.rotation = 90});
    REQUIRE(out.shows_it());
    const QImage shown = Shown::shown(out.window);
    CHECK(qRed(shown.pixel(shown.width() - 4, 4)) > 200);
    CHECK(qRed(shown.pixel(4, 4)) < 100);
}
