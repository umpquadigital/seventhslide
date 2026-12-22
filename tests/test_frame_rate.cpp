// A destination's frame rate: the beats rates tick on, the grid an output's
// transitions step on, how sinks and views keep to their rates and share
// composites, and how the host keeps the setting, checks it, and says how
// often sources should have a new picture.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include "destination_rows.hpp"
#include "output_host_test_helpers.hpp"
#include "recording_sink.hpp"
#include "test_qt_app.hpp"
#include "test_wait.hpp"
#include "view_wake_count.hpp"

#include <seventhslide/model/output_config.hpp>
#include <seventhslide/render/frame_rate.hpp>
#include <seventhslide/render/output_surfaces.hpp>
#include <seventhslide/render/output_window.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/render/presenter_view.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/render/source_frames.hpp>
#include <seventhslide/scene/scene_frame.hpp>
#include <seventhslide/util/frame_ratio.hpp>

#include <QElapsedTimer>
#include <QImage>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <vector>

using namespace std::chrono_literals;
using seventhslide::render::BeatTimer;
using seventhslide::render::frame_period;
using seventhslide::render::is_frame_rate;
using seventhslide::render::k_frame_rates;
using seventhslide::render::OutputWindowHost;
using seventhslide::render::PresenterSeat;
using seventhslide::render::PresenterView;
using seventhslide::render::ScenePresenter;
using seventhslide::render::source_period_for;
using seventhslide::scene::SceneFrame;
using seventhslide::test::RecordingSink;
using seventhslide::test::wait_until;

namespace {

constexpr QSize k_canvas(160, 90);

/// A canvas all of ``color``, cross-fading from the last over ``fade_ms``.
[[nodiscard]] seventhslide::scene::SharedSceneFrame plain(const std::string& color, int fade_ms = 0)
{
    SceneFrame frame;
    frame.output_id = "out-main";
    frame.transition_key = color;
    frame.canvas_width = k_canvas.width();
    frame.canvas_height = k_canvas.height();
    frame.background.type = seventhslide::layout::BackgroundType::Color;
    frame.background.color = color;
    frame.background_transition = seventhslide::model::transition_from_fade(fade_ms > 0, fade_ms);
    return seventhslide::scene::share_frame(frame);
}

/// A canvas showing video item "clip".
[[nodiscard]] seventhslide::scene::SharedSceneFrame clip()
{
    SceneFrame frame;
    frame.mode = seventhslide::scene::SceneMode::Video;
    frame.canvas_width = k_canvas.width();
    frame.canvas_height = k_canvas.height();
    frame.video = seventhslide::scene::SceneVideoMedia{.source = "clip",
                                                       .url = "/static/videos/clip.mp4"};
    return seventhslide::scene::share_frame(frame);
}

/// Gives ``presenter`` a new picture of "clip" each time.
void next_picture(ScenePresenter& presenter, int n)
{
    QImage image(k_canvas, QImage::Format_ARGB32_Premultiplied);
    image.fill(QColor(n % 256, 0, 0));
    presenter.set_source_frames({{"clip", {image, {}}}});
}

[[nodiscard]] nlohmann::json record(const char* id, const char* type,
                                    nlohmann::json extra = nlohmann::json::object())
{
    extra["id"] = id;
    extra["output"] = "out-main";
    extra["type"] = type;
    extra["enabled"] = false;
    return extra;
}

}  // namespace

TEST_CASE("Frame rates of one family share their beats", "[render][frame-rate]")
{
    // Every tick of the slower is one of the faster, however long both run.
    CHECK(frame_period(30) == 2 * frame_period(60));
    CHECK(frame_period(15) == 4 * frame_period(60));
    CHECK(frame_period(25) == 2 * frame_period(50));
    CHECK(frame_period(60) == 2 * frame_period(120));
    CHECK(frame_period(29.97) == 2 * frame_period(59.94));
    CHECK(frame_period(7.5) == 8 * frame_period(60));
    for (const int rate : k_frame_rates) {
        INFO(rate);
        CHECK(is_frame_rate(rate));
        // To a picture in days.
        const auto off = frame_period(rate) * rate - 1s;
        CHECK(std::chrono::abs(off) < 100ns);
    }
}

TEST_CASE("A destination's frame rate can be any from 5 to 120", "[render][frame-rate]")
{
    for (const double rate : {5.0, 12.5, 23.976, 29.0, 29.97, 48.0, 59.94, 72.0, 120.0}) {
        INFO(rate);
        CHECK(is_frame_rate(rate));
        CHECK(std::chrono::duration<double>(frame_period(rate)).count()
              == Catch::Approx(1.0 / rate).epsilon(1e-4));
    }
    for (const double rate : {0.0, -30.0, 4.999, 120.001, std::nan(""), HUGE_VAL}) {
        INFO(rate);
        CHECK_FALSE(is_frame_rate(rate));
    }
}

TEST_CASE("A frame rate written as NTSC's is that rate exactly", "[render][frame-rate]")
{
    using seventhslide::util::frame_ratio;
    using seventhslide::util::FrameRatio;
    CHECK(frame_ratio(29.97) == FrameRatio{30000, 1001});
    CHECK(frame_ratio(59.94) == FrameRatio{60000, 1001});
    CHECK(frame_ratio(119.88) == FrameRatio{120000, 1001});
    for (const double film : {23.97, 23.976, 23.98}) {
        CHECK(frame_ratio(film) == FrameRatio{24000, 1001});
    }
    // Near one is not one.
    CHECK(frame_ratio(30) == FrameRatio{30, 1});
    CHECK(frame_ratio(24) == FrameRatio{24, 1});
    CHECK(frame_ratio(29.95) == FrameRatio{599, 20});
    CHECK(frame_ratio(12.5) == FrameRatio{25, 2});
    CHECK(frame_ratio(33.333) == FrameRatio{33333, 1000});
}

TEST_CASE("Sources draw as often as the fastest destination, and never under about 30 a second",
          "[render][frame-rate]")
{
    CHECK(source_period_for(frame_period(60)) == frame_period(60));
    CHECK(source_period_for(frame_period(50)) == frame_period(50));
    CHECK(source_period_for(frame_period(30)) == frame_period(30));
    // Twice as often as a slower one, so its beat has a picture each time.
    CHECK(source_period_for(frame_period(25)) == frame_period(50));
    CHECK(2 * source_period_for(frame_period(24)) == frame_period(24));
    CHECK(source_period_for(frame_period(15)) == frame_period(30));
    // A card's 59.94 and 29.97 are kept as they are.
    CHECK(source_period_for(16683333ns) == 16683333ns);
    CHECK(source_period_for(33366667ns) == 33366667ns);
}

TEST_CASE("An output's transitions step on its fastest destination's beat", "[render][frame-rate]")
{
    seventhslide::test::ensure_qt_application();
    ScenePresenter presenter;
    using Role = PresenterSeat::Role;
    CHECK(presenter.grid() == frame_period(30));

    // The operator's preview alone, then beside destinations.
    const auto preview = presenter.seat(frame_period(30), Role::Preview);
    CHECK(presenter.grid() == frame_period(30));
    auto slow = presenter.seat(frame_period(15));
    // 30 keeps 15's beat, so the preview need not go down to it.
    CHECK(presenter.grid() == frame_period(30));
    // It would not keep 25's: the destination's own.
    // Nor is a slower one's beat lost: 12.5 beside it is drawn at 25.
    slow->set_period(frame_period(12.5));
    CHECK(presenter.grid() == frame_period(25));
    slow->set_period(frame_period(25));
    CHECK(presenter.grid() == frame_period(25));
    slow->set_period(frame_period(24));
    CHECK(presenter.grid() == frame_period(24));

    auto fast = presenter.seat(frame_period(60));
    CHECK(presenter.grid() == frame_period(60));
    // A destination that stops no longer counts.
    fast.reset();
    CHECK(presenter.grid() == frame_period(24));
    slow.reset();
    CHECK(presenter.grid() == frame_period(30));
}

TEST_CASE("A transition never steps back when its output slows down", "[render][frame-rate]")
{
    seventhslide::test::ensure_qt_application();
    ScenePresenter presenter;
    presenter.present(plain("#000000"));
    const auto slow = presenter.seat(frame_period(15));
    presenter.present(plain("#ffffff", 400));
    REQUIRE(presenter.is_fading());

    // A destination of 60 comes and goes all through it: its grid's last beat
    // is often past the slow one's.
    int last = 0;
    bool fast = false;
    while (presenter.is_fading()) {
        fast = !fast;
        const auto seat = fast ? presenter.seat(frame_period(60)) : nullptr;
        presenter.advance();
        const int now = qRed(presenter.surface(k_canvas, Qt::black).pixel(5, 5));
        REQUIRE(now >= last);
        last = now;
    }
    CHECK(last == 255);
}

TEST_CASE("A slower destination takes the composites of a faster one", "[render][frame-rate]")
{
    seventhslide::test::ensure_qt_application();
    ScenePresenter presenter;
    RecordingSink fast;
    RecordingSink slow;
    fast.set_presenter(&presenter);
    slow.set_presenter(&presenter);
    fast.set_frame_rate(60);
    presenter.present(plain("#000000"));
    REQUIRE(fast.start(QStringLiteral("fast"), k_canvas));
    REQUIRE(slow.start(QStringLiteral("slow"), k_canvas));
    CHECK(fast.period() == frame_period(60));
    CHECK(slow.period() == frame_period(30));
    fast.settle();
    slow.settle();

    const int fast_before = fast.changed_deliveries();
    const int slow_before = slow.changed_deliveries();
    const auto painted_before = presenter.composites_painted_for_test();
    presenter.present(plain("#ffffff", seventhslide::test::scaled(600)));
    fast.presentation_changed();
    slow.presentation_changed();
    REQUIRE(wait_until([&] { return !presenter.is_fading(); }));
    const int fast_moved = fast.changed_deliveries() - fast_before;
    const int slow_moved = slow.changed_deliveries() - slow_before;
    const auto painted =
        static_cast<int>(presenter.composites_painted_for_test() - painted_before);
    INFO("fast " << fast_moved << ", slow " << slow_moved << ", composites " << painted);
    CHECK(slow_moved > 1);
    CHECK(fast_moved > slow_moved);
    // On their own, one for each picture of each.
    CHECK(painted <= fast_moved + slow_moved / 2);
}

TEST_CASE("A live sink takes another frame rate at once", "[render][offscreen][frame-rate]")
{
    seventhslide::test::ensure_qt_application();
    RecordingSink sink;
    CHECK(sink.frame_rate() == 30);
    REQUIRE(sink.start(QStringLiteral("t"), k_canvas));
    CHECK(sink.presenter().grid() == frame_period(30));

    sink.set_frame_rate(60);
    CHECK(sink.is_live());
    CHECK(sink.period() == frame_period(60));
    CHECK(sink.presenter().grid() == frame_period(60));
    const int before = sink.deliveries();
    CHECK(wait_until([&] { return sink.deliveries() >= before + 5; }));

    // One it cannot have is not taken.
    sink.set_frame_rate(121);
    CHECK(sink.frame_rate() == 60);

    // Kept while stopped, and as it starts again.
    sink.stop();
    CHECK(sink.presenter().grid() == frame_period(30));
    sink.set_frame_rate(24);
    REQUIRE(sink.start(QStringLiteral("t"), k_canvas));
    CHECK(sink.period() == frame_period(24));
}

TEST_CASE("Destinations slower than a source share its pictures", "[render][frame-rate]")
{
    seventhslide::test::ensure_qt_application();
    ScenePresenter presenter;
    RecordingSink a;
    RecordingSink b;
    a.set_presenter(&presenter);
    b.set_presenter(&presenter);
    presenter.present(clip());
    next_picture(presenter, 0);
    a.set_frame_rate(25);
    b.set_frame_rate(25);
    REQUIRE(a.start(QStringLiteral("a"), k_canvas));
    REQUIRE(b.start(QStringLiteral("b"), k_canvas));
    a.settle();
    b.settle();

    // A video's pictures, twice as often as the sinks tick and on no beat of
    // theirs: both ask for whichever is the newest.
    int pictures = 0;
    QTimer source;
    source.setTimerType(Qt::PreciseTimer);
    source.setInterval(20);
    QObject::connect(&source, &QTimer::timeout, [&] { next_picture(presenter, ++pictures); });
    const auto painted_before = presenter.composites_painted_for_test();
    source.start();
    const int asked_before = a.changed_deliveries() + b.changed_deliveries();
    REQUIRE(wait_until([&] { return pictures >= 40; }));
    source.stop();
    a.settle();
    b.settle();
    const int asked = a.changed_deliveries() + b.changed_deliveries() - asked_before;
    const auto painted =
        static_cast<int>(presenter.composites_painted_for_test() - painted_before);
    INFO("pictures " << pictures << ", delivered " << asked << ", composites " << painted);
    // One for each two delivered, but for a few a busy computer has a picture
    // come between.
    CHECK(painted <= asked * 3 / 4 + 2);
    CHECK(painted < pictures);
}

TEST_CASE("A view shows no more pictures than its frame rate", "[render][window][view][frame-rate]")
{
    seventhslide::test::ensure_qt_application();
    ScenePresenter presenter;
    presenter.present(clip());
    QQuickWindow window;
    window.resize(k_canvas);
    auto* view = new PresenterView(window.contentItem(), PresenterSeat::Role::Destination);
    view->setSize(k_canvas);
    view->set_frame_rate(15);
    CHECK(view->period() == frame_period(15));
    view->set_presenter(&presenter);
    CHECK(presenter.grid() == frame_period(15));
    window.show();

    // A source four times as fast, waking it for each of its pictures.
    int pictures = 0;
    QTimer source;
    source.setTimerType(Qt::PreciseTimer);
    source.setInterval(16);
    QObject::connect(&source, &QTimer::timeout, [&] { next_picture(presenter, ++pictures); });
    const seventhslide::test::WakeCount wakes({view});
    const auto painted_before = presenter.composites_painted_for_test();
    QElapsedTimer clock;
    clock.start();
    source.start();
    REQUIRE(wait_until([&] { return pictures >= 40; }));
    source.stop();
    const auto painted =
        static_cast<int>(presenter.composites_painted_for_test() - painted_before);
    const auto beats = std::chrono::milliseconds(clock.elapsed()) / frame_period(15);
    INFO("pictures " << pictures << ", composites " << painted << ", beats " << beats);
    CHECK(painted > 1);
    CHECK(painted <= beats + 3);
    // And the count of its wakes sees them, so none counted is none made.
    CHECK(wakes.wakes > 0);

    view->set_presenter(nullptr);
}

TEST_CASE("A view woken again within a picture's time waits for its beat",
          "[render][window][view][frame-rate]")
{
    seventhslide::test::ensure_qt_application();
    ScenePresenter presenter;
    presenter.present(clip());
    next_picture(presenter, 0);
    QQuickWindow window;
    window.resize(k_canvas);
    auto* view = new PresenterView(window.contentItem());
    view->setSize(k_canvas);
    view->set_frame_rate(15);
    view->set_presenter(&presenter);
    window.show();
    auto* timer = view->findChild<BeatTimer*>();
    REQUIRE(timer != nullptr);
    REQUIRE(wait_until([&] { return !timer->is_active(); }));

    // Asleep, having just looked.
    view->refresh();
    REQUIRE_FALSE(timer->is_active());
    next_picture(presenter, 1);
    // Set for its beat, rather than a look queued for the first pass.
    CHECK(timer->is_active());
    view->set_presenter(nullptr);
}

TEST_CASE("A destination's frame rate is kept with it, and checked by its kind",
          "[render][destinations][frame-rate]")
{
    seventhslide::test::ensure_qt_application();
    OutputWindowHost host;
    host.replace_destinations(nlohmann::json::array({
        record("n", "ndi"),
        record("d", "display", {{"frame_rate", 25}}),
        record("b", "bmd", {{"frame_rate", 60}}),
        record("odd", "vcam", {{"frame_rate", 121}}),
        record("words", "vcam", {{"frame_rate", "fast"}}),
    }));
    const auto rate = [&host](const char* id) {
        const auto* d = host.registry().find(QString::fromLatin1(id));
        REQUIRE(d != nullptr);
        return d->frame_rate;
    };
    CHECK(rate("n") == 30);
    CHECK(rate("d") == 25);
    // A Blackmagic card's video mode decides its own.
    CHECK(rate("b") == 30);
    CHECK(rate("odd") == 30);
    CHECK(rate("words") == 30);

    REQUIRE(host.set_destination_frame_rate(QStringLiteral("n"), 60));
    CHECK(rate("n") == 60);
    // One not in the list, kept to three places.
    REQUIRE(host.set_destination_frame_rate(QStringLiteral("d"), 59.94));
    CHECK(rate("d") == 59.94);
    REQUIRE(host.set_destination_frame_rate(QStringLiteral("d"), 47.12345));
    CHECK(rate("d") == 47.123);
    CHECK_FALSE(host.set_destination_frame_rate(QStringLiteral("n"), 4));
    CHECK_FALSE(host.last_error().isEmpty());
    CHECK(rate("n") == 60);
    CHECK_FALSE(host.set_destination_frame_rate(QStringLiteral("b"), 60));
    CHECK_FALSE(host.set_destination_frame_rate(QStringLiteral("nope"), 60));

    // What the list shows, and what the next launch reads back; one left at 30
    // is stored as it always was.
    CHECK(seventhslide::app::destination_rows(host).front().toMap().value(QStringLiteral("frameRate"))
          == 60);
    const auto records = host.destination_records();
    CHECK(records.at(0).value("frame_rate", 0) == 60);
    CHECK_FALSE(records.at(3).contains("frame_rate"));
    OutputWindowHost reloaded;
    reloaded.replace_destinations(records);
    CHECK(reloaded.registry().find(QStringLiteral("n"))->frame_rate == 60);
    CHECK(reloaded.registry().find(QStringLiteral("d"))->frame_rate == 47.123);
}

TEST_CASE("Sources follow the destinations that are running", "[render][window][destinations][frame-rate]")
{
    seventhslide::test::ensure_qt_application();
    OutputWindowHost host;
    QSignalSpy changed(&host, &OutputWindowHost::sourcePeriodChanged);
    CHECK(host.source_period() == frame_period(30));
    const QString dest = seventhslide::test::open_on_first_display(host, QStringLiteral("out-main"));
    host.present(QStringLiteral("out-main"), plain("#204080"));
    CHECK(host.source_period() == frame_period(30));
    CHECK(changed.count() == 0);

    // Its open window takes it at once.
    REQUIRE(host.set_destination_frame_rate(dest, 60));
    auto* window = host.window(QStringLiteral("out-main"));
    REQUIRE(window != nullptr);
    CHECK(window->period() == frame_period(60));
    CHECK(window->presenter()->grid() == frame_period(60));
    CHECK(host.source_period() == frame_period(60));
    CHECK(changed.count() == 1);
    REQUIRE(host.set_destination_frame_rate(dest, 25));
    CHECK(window->presenter()->grid() == frame_period(25));
    CHECK(host.source_period() == frame_period(50));

    // Closed, it counts no more; opened again, it has its own.
    REQUIRE(host.set_destination_enabled(dest, false));
    CHECK(host.source_period() == frame_period(30));
    REQUIRE(host.set_destination_enabled(dest, true));
    CHECK(host.source_period() == frame_period(50));
    host.shutdown();
}

TEST_CASE("Sources follow a sink only while it sends pictures", "[render][destinations][frame-rate]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::render::OutputSurfaces surfaces;
    seventhslide::render::Destination dest;
    dest.id = QStringLiteral("n");
    dest.output_id = QStringLiteral("out-main");
    dest.kind = seventhslide::render::DestinationKind::Ndi;
    dest.frame_rate = 60;
    QString error;
    REQUIRE(surfaces.start_sink(dest, new RecordingSink, k_canvas, error));
    CHECK(surfaces.source_period() == frame_period(60));

    // Sound alone shows no picture.
    dest.video = false;
    surfaces.apply_format(dest);
    CHECK(surfaces.source_period() == frame_period(30));
    dest.video = true;
    surfaces.apply_format(dest);
    CHECK(surfaces.source_period() == frame_period(60));
    CHECK(surfaces.close_sink(dest.id));
    CHECK(surfaces.source_period() == frame_period(30));
}
