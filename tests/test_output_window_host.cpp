#include "destination_rows.hpp"
#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include "output_host_test_helpers.hpp"
#include "pixel_compare.hpp"
#include "recording_sink.hpp"
#include "row_values.hpp"
#include "scene_frame_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <seventhslide/audio/device_sink.hpp>
#include <seventhslide/audio/device_watch.hpp>
#include <seventhslide/audio/mixer.hpp>
#include <seventhslide/render/bmd_runtime.hpp>
#include <seventhslide/render/destination_registry.hpp>
#include <seventhslide/render/ndi_runtime.hpp>
#include <seventhslide/render/output_surfaces.hpp>
#include <seventhslide/render/output_window.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/render/syphon_output.hpp>
#include <seventhslide/render/virtual_camera.hpp>
#include <seventhslide/scene/scene_frame.hpp>
#include <seventhslide/stream/encoder_catalog.hpp>

#include <QCoreApplication>
#include <QGuiApplication>
#include <QImage>
#include <QScreen>
#include <QSignalSpy>
#include <QPointer>
#include <QTest>
#include <QWindow>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <set>
#include <string>
#include <utility>

using Backend = seventhslide::audio::AudioEngine::Backend;
using seventhslide::render::OutputWindowHost;
using seventhslide::scene::SceneFrame;
using seventhslide::scene::SceneMode;
using seventhslide::test::added_destination;
using seventhslide::test::destination_record;
using seventhslide::test::flush_deferred_deletes;
using seventhslide::test::map_with;
using seventhslide::test::plain_frame;
using seventhslide::test::save_picture;
using seventhslide::test::values_of;

namespace {

/// A song's frame for output out-main, with nothing on it but ``color``.
[[nodiscard]] SceneFrame color_frame(std::string color)
{
    auto frame = plain_frame(SceneMode::Song, 1920, 1080, std::move(color));
    frame.output_id = "out-main";
    return frame;
}

/// A sink whose transport will not open.
class RefusingSink final : public seventhslide::test::RecordingSink {
protected:
    bool on_start(QSize /*size*/) override { return false; }
};

/// A host that plays output out-main's sound on the null backend, and a
/// device of that backend.
struct SoundHost {
    SoundHost()
    {
        const auto devices = seventhslide::audio::playback_devices(Backend::Null);
        REQUIRE_FALSE(devices.empty());
        device = QString::fromStdString(devices.front().id);
        mixer.set_routing({{"main"}, {{"out-main", {"main"}}}});
        host.set_sound_backend(Backend::Null);
        host.set_audio_mixer(&mixer);
    }

    [[nodiscard]] bool playing(const QString& id) const { return host.sound_state(id).playing; }

    [[nodiscard]] seventhslide::render::Destination find(const QString& id) const
    {
        const auto* d = host.registry().find(id);
        REQUIRE(d != nullptr);
        return *d;
    }

    QString device;
    /// Before the host, which plays from it for as long as it lives.
    seventhslide::audio::Mixer mixer;
    OutputWindowHost host;
};

}  // namespace

TEST_CASE("An output's window is named for what it shows", "[render]")
{
    OutputWindowHost host;
    seventhslide::test::open_on_first_display(host, QStringLiteral("out-main"));

    host.present_all({seventhslide::scene::share_frame(color_frame("#e04040"))});

    auto* win = host.window(QStringLiteral("out-main"));
    REQUIRE(win != nullptr);
    REQUIRE(win->title().contains(QStringLiteral("song")));

    // With nothing on, the title says so.
    auto nothing = color_frame("#000000");
    nothing.mode = SceneMode::Empty;
    host.present_all({seventhslide::scene::share_frame(nothing)});
    REQUIRE(win->title().contains(QStringLiteral("empty")));
}

TEST_CASE("OutputWindowHost replays the last frame when a window opens later", "[render]")
{
    OutputWindowHost host;

    host.present(QStringLiteral("out-main"), seventhslide::scene::share_frame(color_frame("#e04040")));

    seventhslide::test::open_on_first_display(host, QStringLiteral("out-main"));

    auto* win = host.window(QStringLiteral("out-main"));
    REQUIRE(win != nullptr);
    REQUIRE(win->presenter()->current_frame() != nullptr);
    REQUIRE(win->presenter()->current_frame()->background.color == "#e04040");
    REQUIRE(seventhslide::test::nearly_rgb(seventhslide::test::centre(win->snapshot()).rgb(), 0xe0, 0x40, 0x40));
}

TEST_CASE("A preview-only host takes no destination, and presents to the previews",
          "[render][preview][shows]")
{
    OutputWindowHost audience;
    const QString shown =
        seventhslide::test::open_on_first_display(audience, QStringLiteral("out-main"));

    OutputWindowHost host(OutputWindowHost::Kind::PreviewOnly);
    REQUIRE(host.preview_only());
    REQUIRE_FALSE(audience.preview_only());
    const auto display =
        seventhslide::render::destination_kind_name(seventhslide::render::DestinationKind::Display);
    CHECK(host.add_destination(QStringLiteral("out-main"), display).isEmpty());
    CHECK_FALSE(host.last_error().isEmpty());

    // Another computer's or another show's records are not taken either, so
    // nothing opens and the screen stays the audience host's.
    host.replace_destinations(audience.destination_records());
    CHECK(host.registry().all().empty());
    host.restore();
    CHECK_FALSE(host.is_open(QStringLiteral("out-main")));
    CHECK(audience.is_open(QStringLiteral("out-main")));
    CHECK(audience.registry().find(shown) != nullptr);

    host.present(QStringLiteral("out-main"), seventhslide::scene::share_frame(color_frame("#204060")));
    auto* held = host.hold_presenter(QStringLiteral("out-main"));
    REQUIRE(held != nullptr);
    REQUIRE(held->current_frame() != nullptr);
    CHECK(held->current_frame()->background.color == "#204060");
}

TEST_CASE("A preview's hold keeps its output's presenter until the last release", "[render][preview]")
{
    OutputWindowHost host;
    SceneFrame frame = color_frame("#e04040");
    // Before anything holds it, an output with no destination presents nowhere,
    // but the frame is kept for whatever opens next.
    host.present(QStringLiteral("out-main"), seventhslide::scene::share_frame(frame));

    auto* held = host.hold_presenter(QStringLiteral("out-main"));
    REQUIRE(held != nullptr);
    REQUIRE(held->current_frame() != nullptr);
    REQUIRE(held->current_frame()->background.color == "#e04040");

    SECTION("a destination opening draws the same presenter, and closing leaves it held")
    {
        const QString dest =
            seventhslide::test::open_on_first_display(host, QStringLiteral("out-main"));
        auto* win = host.window(QStringLiteral("out-main"));
        REQUIRE(win != nullptr);
        REQUIRE(win->presenter() == held);
        REQUIRE(host.set_destination_enabled(dest, false));
        REQUIRE(held->current_frame() != nullptr);  // still there
    }
    SECTION("shutting the destinations down keeps a held presenter")
    {
        host.shutdown();
        REQUIRE(held->current_frame() != nullptr);
        frame.background.color = "#40e040";
        host.present(QStringLiteral("out-main"), seventhslide::scene::share_frame(frame));
        REQUIRE(held->current_frame()->background.color == "#40e040");
    }
    SECTION("a deleted output's held presenter lasts until the release")
    {
        (void)seventhslide::test::open_on_first_display(host, QStringLiteral("out-main"));
        host.remove_output(QStringLiteral("out-main"));
        REQUIRE(host.window(QStringLiteral("out-main")) == nullptr);
        REQUIRE(held->current_frame() != nullptr);
    }
    host.release_presenter(QStringLiteral("out-main"));
}

TEST_CASE("A deleted output's last frame goes with it, destinations or none", "[render][preview]")
{
    OutputWindowHost host;
    const QSignalSpy changed(&host, &OutputWindowHost::changed);
    const QSignalSpy edited(&host, &OutputWindowHost::destinationsEdited);
    // Only a preview has shown it.
    host.present(QStringLiteral("out-main"), seventhslide::scene::share_frame(color_frame("#204060")));
    host.remove_output(QStringLiteral("out-main"));

    auto* held = host.hold_presenter(QStringLiteral("out-main"));
    REQUIRE(held != nullptr);
    CHECK(held->current_frame() == nullptr);
    host.release_presenter(QStringLiteral("out-main"));
    // No destination went: nothing to list anew, and nothing to save.
    CHECK(changed.isEmpty());
    CHECK(edited.isEmpty());
}

TEST_CASE("An output draws a picture that arrives after it was drawn without it", "[render][preview]")
{
    const seventhslide::test::TempDir root;
    OutputWindowHost host;
    host.set_static_root(root.path);
    auto frame = plain_frame(SceneMode::Song, 160, 90);
    frame.output_id = "out-main";
    frame.background.type = seventhslide::layout::BackgroundType::Image;
    frame.background.image = "/static/images/late.png";
    host.present(QStringLiteral("out-main"), seventhslide::scene::share_frame(frame));
    auto* held = host.hold_presenter(QStringLiteral("out-main"));
    REQUIRE(held != nullptr);
    const auto centre = [&] {
        return held->surface(QSize(160, 90), Qt::black).pixelColor(80, 45);
    };
    CHECK(centre() != QColor(Qt::red));

    // Another picture arriving: nothing drawn again.
    const auto before = held->revision();
    host.forget_missing_pictures({"/static/images/other.png"});
    CHECK(held->revision() == before);

    save_picture(root.path / "images" / "late.png", {16, 9}, Qt::red);
    host.forget_missing_pictures({"/static/images/late.png"});
    CHECK(held->revision() != before);
    CHECK(centre() == QColor(Qt::red));

    // Nothing missing: nothing drawn again.
    const auto after = held->revision();
    host.forget_missing_pictures({"/static/images/late.png"});
    CHECK(held->revision() == after);
}

TEST_CASE("A destination that will not start leaves nothing drawing its output",
          "[render][destinations]")
{
    seventhslide::render::OutputSurfaces surfaces;
    const QString main = QStringLiteral("out-main");
    const auto frame = seventhslide::scene::share_frame(color_frame("#204060"));
    surfaces.present(main, frame);
    const auto held = frame.use_count();

    seventhslide::render::Destination dest;
    dest.id = QStringLiteral("refused");
    dest.output_id = main;
    dest.kind = seventhslide::render::DestinationKind::Ndi;
    QString error;
    CHECK_FALSE(surfaces.start_sink(dest, new RefusingSink, QSize(160, 90), error));
    CHECK_FALSE(surfaces.is_open(main));
    CHECK(frame.use_count() == held);

    // Beside one that runs, that one draws on.
    auto* sink = new seventhslide::test::RecordingSink;
    dest.id = QStringLiteral("runs");
    REQUIRE(surfaces.start_sink(dest, sink, QSize(160, 90), error));
    dest.id = QStringLiteral("refused");
    CHECK_FALSE(surfaces.start_sink(dest, new RefusingSink, QSize(160, 90), error));
    surfaces.present(main, seventhslide::scene::share_frame(color_frame("#e04040")));
    CHECK(sink->presenter().current_frame()->background.color == "#e04040");
}

TEST_CASE("OutputWindowHost shutdown keeps assignment intent", "[render]")
{
    OutputWindowHost host;

    const QString dest = seventhslide::test::open_on_first_display(host, QStringLiteral("out-foldback"));

    host.shutdown();
    REQUIRE_FALSE(host.is_open(QStringLiteral("out-foldback")));
    REQUIRE(host.window(QStringLiteral("out-foldback")) == nullptr);
    // Windows are deleted on the next event loop pass, never inside the
    // window event handling a shutdown can run from.
    flush_deferred_deletes();
    for (QWindow* w : QGuiApplication::allWindows()) {
        REQUIRE(qobject_cast<seventhslide::render::OutputWindow*>(w) == nullptr);
    }

    // Assignment retained -> restore reopens when the output name is still valid.
    host.restore();
    REQUIRE(host.is_open(QStringLiteral("out-foldback")));

    REQUIRE(host.set_destination_enabled(dest, false));
    REQUIRE_FALSE(host.is_open(QStringLiteral("out-foldback")));
}

TEST_CASE("A destination moves up and down its own output's list", "[render]")
{
    OutputWindowHost host;
    const QString main = QStringLiteral("out-main");
    const QString a = added_destination(host, main, QStringLiteral("display"));
    // Another output's destination between them in the shared list.
    const QString other = added_destination(host, QStringLiteral("out-stage"), QStringLiteral("display"));
    const QString b = added_destination(host, main, QStringLiteral("display"));

    const auto order = [&](const QString& output) {
        return values_of(seventhslide::app::destination_rows(host, output), "id");
    };
    QSignalSpy edited(&host, &OutputWindowHost::destinationsEdited);

    // B passes A, stepping over the other output's.
    REQUIRE(host.move_destination(b, -1));
    CHECK(order(main) == QStringList{b, a});
    CHECK(order(QStringLiteral("out-stage")) == QStringList{other});
    CHECK(edited.count() == 1);

    // Nothing above the first or below the last; an unknown id moves nothing.
    CHECK_FALSE(host.move_destination(b, -1));
    CHECK_FALSE(host.move_destination(a, 1));
    CHECK_FALSE(host.move_destination(other, 1));
    CHECK_FALSE(host.move_destination(QStringLiteral("nope"), 1));
    CHECK(edited.count() == 1);

    REQUIRE(host.move_destination(b, 1));
    CHECK(order(main) == QStringList{a, b});
}

TEST_CASE("last_error is about the last edit, not one before it", "[render]")
{
    OutputWindowHost host;
    const QString main = QStringLiteral("out-main");
    const QString a = added_destination(host, main, QStringLiteral("display"));
    const QString b = added_destination(host, main, QStringLiteral("display"));
    const QString missing = QStringLiteral("missing");
    const QString screen = seventhslide::test::first_display_key(host);
    const auto refuse_another_edit = [&] {
        REQUIRE_FALSE(host.set_destination_format(a, 0, false));
        REQUIRE_FALSE(host.last_error().isEmpty());
    };

    // Refused with nothing to say about why.
    refuse_another_edit();
    CHECK_FALSE(host.set_destination_target(a, QStringLiteral("serial:nope")));
    CHECK(host.last_error().isEmpty());
    refuse_another_edit();
    CHECK_FALSE(host.set_destination_name(missing, QStringLiteral("X")));
    CHECK(host.last_error().isEmpty());
    refuse_another_edit();
    CHECK_FALSE(host.move_destination(a, -1));
    CHECK(host.last_error().isEmpty());
    refuse_another_edit();
    CHECK(host.add_destination(main, QStringLiteral("nothing")).isEmpty());
    CHECK(host.last_error().isEmpty());
    refuse_another_edit();
    CHECK_FALSE(host.remove_destination(missing));
    CHECK(host.last_error().isEmpty());

    // Done.
    refuse_another_edit();
    CHECK(host.set_destination_target(a, screen));
    CHECK(host.last_error().isEmpty());
    refuse_another_edit();
    CHECK(host.set_destination_name(a, QStringLiteral("House Left")));
    CHECK(host.last_error().isEmpty());
    refuse_another_edit();
    CHECK(host.move_destination(b, -1));
    CHECK(host.last_error().isEmpty());
    refuse_another_edit();
    const QString added = added_destination(host, main, QStringLiteral("display"));
    CHECK(host.last_error().isEmpty());
    refuse_another_edit();
    CHECK(host.remove_destination(added));
    CHECK(host.last_error().isEmpty());
}

TEST_CASE("An output renamed keeps its window and what it shows; deleted, it has none", "[render]")
{
    OutputWindowHost host;
    seventhslide::test::open_on_first_display(host, QStringLiteral("out-main"));
    host.present(QStringLiteral("out-main"), seventhslide::scene::share_frame(color_frame("#112233")));
    // Another one removed leaves it open.
    REQUIRE(host.remove_destination(
        added_destination(host, QStringLiteral("out-main"), QStringLiteral("display"))));
    REQUIRE(host.is_open(QStringLiteral("out-main")));

    // A rename is only a new title: the destination, its window and the
    // output's presentation all stay with the output id.
    host.set_output_names({{QStringLiteral("out-main"), QStringLiteral("Auditorium")}});
    REQUIRE(seventhslide::app::destination_rows(host, QStringLiteral("out-main")).size() == 1);
    REQUIRE(host.window(QStringLiteral("out-main"))->title().contains(QStringLiteral("Auditorium")));
    REQUIRE(host.window(QStringLiteral("out-main"))->presenter()->current_frame()->background.color
            == "#112233");

    host.remove_output(QStringLiteral("out-main"));
    REQUIRE(seventhslide::app::destination_rows(host, QStringLiteral("out-main")).isEmpty());
    REQUIRE_FALSE(host.is_open(QStringLiteral("out-main")));
}

TEST_CASE("OutputWindowHost sends one output to two windows", "[render]")
{
    OutputWindowHost host;
    const QString out = QStringLiteral("out-main");
    for (int i = 0; i < 2; ++i) {
        const QString id = added_destination(host, out, QStringLiteral("window"));
        REQUIRE(host.set_destination_enabled(id, true));
    }

    const auto rows = seventhslide::app::destination_rows(host, out);
    REQUIRE(rows.size() == 2);
    for (const auto& row : rows) {
        CHECK(row.toMap().value(QStringLiteral("live")).toBool());
    }
    REQUIRE(host.is_open(out));

    host.present(out, seventhslide::scene::share_frame(color_frame("#445566")));
    int windows = 0;
    for (QWindow* w : QGuiApplication::allWindows()) {
        if (const auto* shown = qobject_cast<seventhslide::render::OutputWindow*>(w)) {
            ++windows;
            REQUIRE(shown->presenter() != nullptr);
            REQUIRE(shown->presenter()->current_frame() != nullptr);
            CHECK(shown->presenter()->current_frame()->background.color == "#445566");
        }
    }
    CHECK(windows == 2);
}

TEST_CASE("OutputWindowHost enabling a display steals it from another output", "[render]")
{
    // One on a screen of its own, which is not plugged in.
    OutputWindowHost host;
    host.replace_destinations(nlohmann::json::array({destination_record(
        "away", "display", {{"key", "serial:nope"}, {"output", "out-lobby"}, {"enabled", true}})}));

    const QString main_id =
        added_destination(host, QStringLiteral("out-main"), QStringLiteral("display"));
    const QString fold_id =
        added_destination(host, QStringLiteral("out-foldback"), QStringLiteral("display"));
    const QString key = seventhslide::test::first_display_key(host);
    REQUIRE(host.set_destination_target(main_id, key));
    REQUIRE(host.set_destination_target(fold_id, key));
    REQUIRE(host.set_destination_enabled(main_id, true));
    REQUIRE(host.is_open(QStringLiteral("out-main")));

    REQUIRE(host.set_destination_enabled(fold_id, true));
    REQUIRE(host.is_open(QStringLiteral("out-foldback")));
    REQUIRE_FALSE(host.is_open(QStringLiteral("out-main")));
    // Only a display on the same screen is switched off.
    CHECK(host.registry().find(QStringLiteral("away"))->enabled);
}

TEST_CASE("OutputWindowHost destination names and type catalog", "[render]")
{
    OutputWindowHost host;

    const auto types = seventhslide::app::destination_type_rows();
    const auto available = [&types](const QString& type) {
        INFO("type " << type.toStdString());
        const auto row = map_with(types, "type", type);
        REQUIRE_FALSE(row.isEmpty());
        return row.value(QStringLiteral("available")).toBool();
    };
    REQUIRE(available(QStringLiteral("display")));
    REQUIRE(available(QStringLiteral("window")));
    // A sound device is always there to add; one not plugged in is missing.
    REQUIRE(available(QStringLiteral("audio")));
    REQUIRE(available(QStringLiteral("vcam"))
            == seventhslide::render::virtual_camera_implemented());
    // NDI is greyed out unless the operator installed a runtime themselves -
    // SeventhSlide never ships one.
    REQUIRE(available(QStringLiteral("ndi")) == seventhslide::render::ndi_runtime_available());
    // Likewise Blackmagic: greyed out unless the operator installed Desktop
    // Video. The row follows the driver, not a card: with a driver and no card
    // it can be added, and the destination reports a missing device.
    REQUIRE(available(QStringLiteral("bmd")) == seventhslide::render::bmd_runtime_available());
    // It needs only a folder.
    REQUIRE(available(QStringLiteral("record")));
    // SRT and RTMP wherever FFmpeg was built with them.
    REQUIRE(available(QStringLiteral("srt")) == seventhslide::stream::srt_supported());
    REQUIRE(available(QStringLiteral("rtmp")) == seventhslide::stream::rtmp_supported());

    REQUIRE(available(QStringLiteral("syphon")) == seventhslide::render::syphon_implemented());

    // Every kind says whether this system can have it at all: all but a
    // virtual camera off Linux and Syphon off macOS, which the add menu then
    // leaves out.
    for (const auto& v : types) {
        const auto m = v.toMap();
        const QString type = m.value(QStringLiteral("type")).toString();
        INFO(type.toStdString());
        const bool built = type == QLatin1String("vcam") ? seventhslide::render::virtual_camera_implemented()
                           : type == QLatin1String("syphon") ? seventhslide::render::syphon_implemented()
                                                             : true;
        CHECK(m.value(QStringLiteral("built")).toBool() == built);
    }

    // Without the runtime an NDI destination is refused. One in the library's
    // records is there all the same, and can be named and set up.
    REQUIRE(host.add_destination(QStringLiteral("out-main"), QStringLiteral("ndi")).isEmpty()
            == !seventhslide::render::ndi_runtime_available());
    seventhslide::render::DestinationRegistry registry;
    registry.set_output_names({{QStringLiteral("out-main"), QStringLiteral("Main")}});
    const auto ndi = seventhslide::render::DestinationKind::Ndi;
    CHECK(registry.add(QStringLiteral("out-main"), ndi).target_key == QStringLiteral("SeventhSlide Main"));
    const auto second = registry.add(QStringLiteral("out-main"), ndi);
    CHECK(second.target_key == QStringLiteral("SeventhSlide Main 2"));
    CHECK_FALSE(second.alpha);
    CHECK(second.audio);
    host.replace_destinations(registry.records());
    REQUIRE_FALSE(host.set_destination_source_name(second.id, QStringLiteral("SeventhSlide Main")));
    REQUIRE_FALSE(host.last_error().isEmpty());
    REQUIRE(host.set_destination_source_name(second.id, QStringLiteral("Stage Left")));
    REQUIRE(host.set_destination_alpha(second.id, true));
    CHECK(host.registry().find(second.id)->alpha);
    host.remove_output(QStringLiteral("out-main"));

    const auto names = [&host](const QString& output) {
        return values_of(seventhslide::app::destination_rows(host, output), "name");
    };
    const QString id = added_destination(host, QStringLiteral("out-main"), QStringLiteral("display"));
    CHECK(names(QStringLiteral("out-main")) == QStringList{"Display 1"});
    host.add_destination(QStringLiteral("out-main"), QStringLiteral("display"));
    CHECK(names(QStringLiteral("out-main")) == QStringList{"Display 1", "Display 2"});
    host.add_destination(QStringLiteral("out-foldback"), QStringLiteral("display"));
    CHECK(names(QStringLiteral("out-foldback")) == QStringList{"Display 1"});

    REQUIRE(host.set_destination_name(id, QStringLiteral("  House Left  ")));
    CHECK(names(QStringLiteral("out-main")) == QStringList{"House Left", "Display 2"});
    // Cleared, it is called by its kind again.
    REQUIRE(host.set_destination_name(id, QStringLiteral("  ")));
    CHECK(names(QStringLiteral("out-main")) == QStringList{"Display 1", "Display 2"});
}

TEST_CASE("A new destination is numbered past every title the list shows", "[render][destinations]")
{
    OutputWindowHost host;
    const auto name = [&host](qsizetype row) {
        return seventhslide::app::destination_rows(host, QStringLiteral("main"))
            .value(row).toMap().value(QStringLiteral("name")).toString();
    };
    // Its name cleared, the first is called by its kind and number.
    const QString first = added_destination(host, QStringLiteral("main"), QStringLiteral("display"));
    REQUIRE(host.set_destination_name(first, QString()));
    REQUIRE(name(0) == QStringLiteral("Display 1"));

    host.add_destination(QStringLiteral("main"), QStringLiteral("display"));
    CHECK(name(0) == QStringLiteral("Display 1"));
    CHECK(name(1) == QStringLiteral("Display 2"));
}

TEST_CASE("A destination's copy is off, last, with its settings and a name of its own", "[render][destinations]")
{
    OutputWindowHost host;
    host.replace_destinations(nlohmann::json::array({
        destination_record("n", "ndi", {{"name", "Wall 1"}, {"key", "Wall 9"}, {"enabled", true},
                                        {"ignore_live", true}, {"alpha", true}, {"audio", false},
                                        {"max_height", 720}, {"frame_rate", 25.0}, {"rotation", 90},
                                        {"shows", "grid"},
                                        {"grid", {{"columns", 3}, {"rows", 2}, {"column", 1}}}}),
        destination_record("other", "ndi", {{"output", "out-stage"}, {"name", "Wall 3"}, {"key", "wall 10"}}),
        destination_record("last", "ndi", {{"name", "wall 2"}, {"key", "Foyer"}}),
    }));
    const auto before = host.destination_records();
    QSignalSpy edited(&host, &OutputWindowHost::destinationsEdited);

    const QString id = host.duplicate_destination(QStringLiteral("n"));
    REQUIRE_FALSE(id.isEmpty());
    CHECK(edited.count() == 1);
    const auto after = host.destination_records();
    REQUIRE(after.size() == 4);
    for (std::size_t i = 0; i < before.size(); ++i) {
        CHECK(after[i] == before[i]);
    }
    // Numbered past its own output's titles, and every output's NDI sources.
    auto copy = before[0];
    copy.update({{"id", id.toStdString()}, {"enabled", false}, {"name", "Wall 3"}, {"key", "Wall 11"}});
    CHECK(after[3] == copy);

    // One with no name is numbered from the title the list shows.
    REQUIRE(host.set_destination_name(QStringLiteral("last"), QString()));
    REQUIRE(host.registry().titles().value(2) == QStringLiteral("NDI 1"));
    CHECK(host.registry().find(host.duplicate_destination(QStringLiteral("last")))->name == QStringLiteral("NDI 2"));

    CHECK(host.duplicate_destination(QStringLiteral("nope")).isEmpty());
    CHECK(host.registry().all().size() == 5);

    // A Syphon source's name is its own among Syphon's.
    host.replace_destinations(nlohmann::json::array({destination_record("n", "ndi", {{"key", "Main 2"}}),
                                                     destination_record("s", "syphon", {{"key", "Main"}})}));
    CHECK(host.registry().find(host.duplicate_destination(QStringLiteral("s")))->target_key == QStringLiteral("Main 2"));
}

TEST_CASE("A destination's copy takes no screen, port or sound device of another's", "[render][destinations]")
{
    const nlohmann::json sound{{"first", 1}, {"channels", 1}, {"mono", true}, {"delay_ms", 40}};
    OutputWindowHost host;
    host.replace_destinations(nlohmann::json::array({
        destination_record("d", "display", {{"key", "serial:gone"}, {"audio_device", "hdmi-1"}, {"sound", sound}}),
        destination_record("w", "window", {{"bounds", "100,120,640,360"}, {"audio_device", "hdmi-2"}}),
        destination_record("in", "srt", {{"stream", {{"port", 9000}, {"codec", "h265"},
                                                     {"passphrase", "correct horse battery"}}}}),
        destination_record("out", "srt", {{"stream", {{"mode", "caller"}, {"host", "studio.local"}, {"port", 9100}}}}),
    }));
    const auto copy_of = [&host](const QString& id) {
        const auto* copy = host.registry().find(host.duplicate_destination(id));
        REQUIRE(copy != nullptr);
        return *copy;
    };

    // The screen no other has; with none left, its source's.
    const auto display = copy_of(QStringLiteral("d"));
    CHECK(display.target_key == seventhslide::test::first_display_key(host));
    CHECK(display.audio_device.isEmpty());
    CHECK(display.sound == host.registry().find(QStringLiteral("d"))->sound);
    if (QGuiApplication::screens().size() == 1) {
        CHECK(copy_of(QStringLiteral("d")).target_key == QStringLiteral("serial:gone"));
    }

    const auto window = copy_of(QStringLiteral("w"));
    CHECK(window.bounds == QStringLiteral("100,120,640,360"));
    CHECK(window.audio_device.isEmpty());

    // A port of its own to wait on; the address it sends to is kept.
    const auto waiting = copy_of(QStringLiteral("in"));
    auto stream = host.registry().find(QStringLiteral("in"))->stream;
    stream.port = 9001;
    CHECK(waiting.stream == stream);
    CHECK(waiting.target_key == QString::fromStdString(seventhslide::stream::address_text(stream)));
    const auto sending = copy_of(QStringLiteral("out"));
    CHECK(sending.stream == host.registry().find(QStringLiteral("out"))->stream);
    CHECK(sending.target_key == QStringLiteral("srt://studio.local:9100"));
}

TEST_CASE("OutputWindowHost virtual camera destinations", "[render][vcam]")
{
    OutputWindowHost host;

    if (!seventhslide::render::virtual_camera_implemented()) {
        REQUIRE(host.add_destination(QStringLiteral("out-main"), QStringLiteral("vcam")).isEmpty());
        return;
    }

    const QString id = added_destination(host, QStringLiteral("out-main"), QStringLiteral("vcam"));
    const auto listed = seventhslide::app::destination_rows(host, QStringLiteral("out-main"));
    REQUIRE(listed.size() == 1);
    REQUIRE(listed.front().toMap().value(QStringLiteral("type")).toString()
            == QStringLiteral("vcam"));
    REQUIRE(listed.front().toMap().value(QStringLiteral("name")).toString()
            == QStringLiteral("Virtual camera 1"));
    REQUIRE_FALSE(listed.front().toMap().value(QStringLiteral("enabled")).toBool());

    const auto devices = seventhslide::render::list_virtual_camera_devices();
    const bool enabled = host.set_destination_enabled(id, true);
    if (devices.empty()) {
        REQUIRE_FALSE(enabled);
        REQUIRE_FALSE(host.last_error().isEmpty());
        REQUIRE_FALSE(host.is_open(QStringLiteral("out-main")));
    } else {
        REQUIRE(enabled);
        REQUIRE(host.is_open(QStringLiteral("out-main")));
        host.present(QStringLiteral("out-main"),
                     seventhslide::scene::share_frame(color_frame("#112233")));
        const auto live = seventhslide::app::destination_rows(host, QStringLiteral("out-main")).front().toMap();
        REQUIRE(live.value(QStringLiteral("live")).toBool());
        REQUIRE(host.set_destination_enabled(id, false));
        REQUIRE_FALSE(host.is_open(QStringLiteral("out-main")));
    }

    REQUIRE_FALSE(host.set_destination_target(id, QStringLiteral("serial:nope")));
    REQUIRE(host.remove_destination(id));
    REQUIRE(seventhslide::app::destination_rows(host, QStringLiteral("out-main")).isEmpty());
}

TEST_CASE("The rows of cameras, cards and the NDI runtime are read with no host", "[render][vcam][bmd]")
{
    QStringList cameras;
    for (const auto& camera : seventhslide::render::list_virtual_camera_devices()) {
        cameras.push_back(camera.path);
    }
    CHECK(values_of(seventhslide::app::virtual_camera_rows(nullptr), "key") == cameras);
    CHECK(seventhslide::app::blackmagic_device_rows(nullptr).size()
          == static_cast<qsizetype>(seventhslide::render::bmd_list_devices().size()));
    CHECK(seventhslide::app::blackmagic_mode_rows(QStringLiteral("no-such-device")).isEmpty());

    const auto ndi = seventhslide::app::ndi_runtime_row();
    CHECK(ndi.value(QStringLiteral("available")).toBool()
          == seventhslide::render::ndi_runtime_available());
    CHECK(ndi.value(QStringLiteral("message")).toString().isEmpty()
          == seventhslide::render::ndi_runtime_available());
}

TEST_CASE("A Blackmagic destination does not start with no driver or no card, and says why", "[render][bmd]")
{
    OutputWindowHost host;
    const QString main = QStringLiteral("out-main");
    const bool driver = seventhslide::render::bmd_runtime_available();
    const QVariantMap info = seventhslide::app::bmd_runtime_row();
    REQUIRE(info.value(QStringLiteral("available")).toBool() == driver);
    CHECK(host.add_destination(main, QStringLiteral("bmd")).isEmpty() == !driver);

    if (seventhslide::render::bmd_list_devices().empty()) {
        host.replace_destinations(nlohmann::json::array({destination_record("b", "bmd")}));
        REQUIRE_FALSE(host.set_destination_enabled(QStringLiteral("b"), true));
        REQUIRE_FALSE(host.last_error().isEmpty());
        CHECK(host.last_error() == info.value(QStringLiteral("message")).toString());
        CHECK_FALSE(host.is_open(main));
    }
}

TEST_CASE("A Blackmagic destination's video mode is kept with its device", "[render][bmd]")
{
    // A record loads without a card or driver.
    OutputWindowHost host;
    host.replace_destinations(nlohmann::json::array({destination_record("b", "bmd")}));
    const QString id = QStringLiteral("b");

    // An unattached device and an arbitrary mode are still recorded: the
    // operator may be setting a machine up before the card arrives.
    REQUIRE(host.set_destination_target(id, QStringLiteral("some-device")));
    REQUIRE(host.set_destination_bmd_mode(id, QStringLiteral("Hi59")));

    const auto d = seventhslide::app::destination_rows(host).front().toMap();
    REQUIRE(d.value(QStringLiteral("targetKey")).toString() == QStringLiteral("some-device"));
    REQUIRE(d.value(QStringLiteral("modeKey")).toString() == QStringLiteral("Hi59"));

    // Switching device clears the mode: a mode from one card is not
    // necessarily offered by another.
    REQUIRE(host.set_destination_target(id, QStringLiteral("other-device")));
    REQUIRE(values_of(seventhslide::app::destination_rows(host), "modeKey") == QStringList{""});
}

TEST_CASE("A Syphon destination has a source name of its own, on every system",
          "[render][syphon][destinations]")
{
    using seventhslide::render::DestinationKind;
    seventhslide::render::DestinationRegistry registry;
    registry.set_output_names({{QStringLiteral("out-main"), QStringLiteral("Main")}});
    const QString output = QStringLiteral("out-main");
    const QString first = registry.add(output, DestinationKind::Syphon).id;
    const auto& second = registry.add(output, DestinationKind::Syphon);
    CHECK(registry.find(first)->target_key == QStringLiteral("Main"));
    CHECK(second.target_key == QStringLiteral("Main 2"));
    CHECK_FALSE(second.alpha);
    const QString id = second.id;
    const QString ndi = registry.add(output, DestinationKind::Ndi).id;

    OutputWindowHost host;
    host.replace_destinations(registry.records());
    const auto name = [&] { return host.registry().find(id)->target_key; };
    CHECK_FALSE(host.set_destination_source_name(id, QStringLiteral("main")));
    CHECK(host.last_error().contains(QStringLiteral("Another Syphon destination")));
    CHECK_FALSE(host.set_destination_source_name(id, QStringLiteral("  ")));
    CHECK(name() == QStringLiteral("Main 2"));
    // NDI's names are apart, and only they do without parentheses.
    CHECK(host.set_destination_source_name(id, host.registry().find(ndi)->target_key));
    CHECK(host.set_destination_source_name(id, QStringLiteral(" Main  (Left)")));
    CHECK(name() == QStringLiteral("Main (Left)"));

    CHECK(host.set_destination_alpha(id, true));
    OutputWindowHost loaded;
    loaded.replace_destinations(host.registry().records());
    const auto* kept = loaded.registry().find(id);
    REQUIRE(kept != nullptr);
    CHECK(kept->kind == DestinationKind::Syphon);
    CHECK(kept->target_key == QStringLiteral("Main (Left)"));
    CHECK(kept->alpha);
    CHECK(loaded.devices().target_missing(*kept) == !seventhslide::render::syphon_implemented());

    if (!seventhslide::render::syphon_implemented()) {
        CHECK_FALSE(host.set_destination_enabled(id, true));
        CHECK(host.last_error().contains(QStringLiteral("macOS only")));
    }
}

TEST_CASE("OutputWindowHost's NDI destinations send their output's mix", "[render][ndi][audio]")
{
    if (!seventhslide::render::ndi_runtime_available()) {
        SKIP("no NDI runtime installed");
    }
    seventhslide::audio::Mixer mixer;
    mixer.set_routing({{"main"}, {{"out-main", {"main"}}}});
    OutputWindowHost host;
    host.set_output_names({{QStringLiteral("out-main"), QStringLiteral("Main")}});
    host.set_audio_mixer(&mixer);
    const QString ndi = added_destination(host, QStringLiteral("out-main"), QStringLiteral("ndi"));
    REQUIRE(host.set_destination_source_name(ndi, QStringLiteral("SeventhSlide HostAudioTest")));
    REQUIRE(host.set_destination_enabled(ndi, true));
    CHECK(host.outputs_sending_audio() == QStringList{QStringLiteral("out-main")});

    // The mixer taken back, the sender stays up with pictures only; given
    // again, the sound returns.
    host.set_audio_mixer(nullptr);
    CHECK(host.outputs_sending_audio().isEmpty());
    host.set_audio_mixer(&mixer);
    CHECK(host.outputs_sending_audio() == QStringList{QStringLiteral("out-main")});
    host.shutdown();
    CHECK(host.outputs_sending_audio().isEmpty());
}

TEST_CASE("OutputWindowHost plays a display's sound on its device while its window is open",
          "[render][audio]")
{
    SoundHost sound;
    auto& host = sound.host;
    const QString device = sound.device;
    const QString d = added_destination(host, QStringLiteral("out-main"), QStringLiteral("display"));
    // No device until one is chosen.
    CHECK(values_of(seventhslide::app::destination_rows(host), "audioDevice") == QStringList{""});
    REQUIRE(host.set_destination_audio_device(d, device));
    // Chosen, but the window is not open: silent.
    CHECK_FALSE(sound.playing(d));

    REQUIRE(host.set_destination_enabled(d, true));
    CHECK(sound.playing(d));
    CHECK(host.outputs_sending_audio() == QStringList{QStringLiteral("out-main")});
    const auto row = seventhslide::app::destination_rows(host).front().toMap();
    CHECK(row.value(QStringLiteral("audioDevice")).toString() == device);
    CHECK(row.value(QStringLiteral("soundPlaying")).toBool());

    // A device that is not there stays silent; back to one that is, it plays.
    REQUIRE(host.set_destination_audio_device(d, QStringLiteral("unplugged-projector")));
    CHECK_FALSE(sound.playing(d));
    CHECK(host.outputs_sending_audio().isEmpty());
    REQUIRE(host.set_destination_audio_device(d, device));
    CHECK(sound.playing(d));
    // None.
    REQUIRE(host.set_destination_audio_device(d, {}));
    CHECK_FALSE(sound.playing(d));
    REQUIRE(host.set_destination_audio_device(d, device));

    // The window closed, and open again.
    REQUIRE(host.set_destination_enabled(d, false));
    CHECK_FALSE(sound.playing(d));
    REQUIRE(host.set_destination_enabled(d, true));
    CHECK(sound.playing(d));
    // The mixer taken back, and given again.
    host.set_audio_mixer(nullptr);
    CHECK_FALSE(sound.playing(d));
    host.set_audio_mixer(&sound.mixer);
    CHECK(sound.playing(d));

    // Only a display has a sound device: a record says what kind it is.
    OutputWindowHost other;
    other.replace_destinations(nlohmann::json::array({destination_record("n", "ndi")}));
    CHECK_FALSE(other.set_destination_audio_device(QStringLiteral("n"), device));
    CHECK_FALSE(host.set_destination_audio_device(QStringLiteral("nope"), device));

    host.shutdown();
    CHECK_FALSE(sound.playing(d));
}

TEST_CASE("A display's sound devices list the likeliest first", "[render][audio]")
{
    const std::vector<seventhslide::audio::DeviceInfo> devices{
        {"alsa_output.analog", "Built-in Audio Analog Stereo", true},
        {"alsa_output.hdmi", "HDA NVidia Digital Stereo (HDMI)", false},
        {"alsa_output.usb", "Scarlett 2i2 3rd Gen", false},
    };
    const auto rows = seventhslide::app::sound_device_rows(QStringLiteral("HDMI-1"), devices);
    const QString analog = QStringLiteral("alsa_output.analog");
    const QString hdmi = QStringLiteral("alsa_output.hdmi");
    const QString usb = QStringLiteral("alsa_output.usb");
    // None first, then the device whose name shares a word with the screen.
    // The rest keep the system's order.
    REQUIRE(values_of(rows, "key") == QStringList{"", hdmi, analog, usb});
    CHECK(rows[3].toMap().value(QStringLiteral("label")).toString()
          == QStringLiteral("Scarlett 2i2 3rd Gen"));
    // A screen with nothing in common leaves the order alone.
    CHECK(values_of(seventhslide::app::sound_device_rows(QStringLiteral("DP-2"), devices), "key")
          == QStringList{"", analog, hdmi, usb});
    // A sound device destination has a device always: no None.
    CHECK(values_of(seventhslide::app::sound_device_rows(QStringLiteral("HDMI-1"), devices, false), "key")
          == QStringList{hdmi, analog, usb});
}

TEST_CASE("A sound device destination plays its output's sound, and again once its device is back",
          "[render][audio][destinations]")
{
    using seventhslide::test::wait_until;
    const auto devices = seventhslide::audio::playback_devices(Backend::Null);
    REQUIRE_FALSE(devices.empty());
    const QString device = QString::fromStdString(devices.front().id);
    // The devices plugged in, as the watch lists them.
    std::atomic<bool> plugged{true};
    const seventhslide::audio::DeviceWatch watch(
        [&plugged, devices] {
            return plugged ? devices : std::vector<seventhslide::audio::DeviceInfo>{};
        },
        std::chrono::milliseconds(10));
    REQUIRE(wait_until([&watch] { return watch.generation() > 0; }));

    SoundHost sound;
    auto& host = sound.host;
    host.set_device_watch(&watch);
    const auto row = [&host] { return seventhslide::app::destination_rows(host).front().toMap(); };

    // Added, it is given a device none plays on, of those plugged in.
    const QString a = added_destination(host, QStringLiteral("out-main"), QStringLiteral("audio"));
    CHECK(sound.find(a).target_key == device);
    CHECK_FALSE(sound.find(a).video);
    CHECK(sound.find(a).audio);
    CHECK(row().value(QStringLiteral("screenLabel")).toString()
          == QString::fromStdString(devices.front().name));
    CHECK_FALSE(sound.playing(a));

    REQUIRE(host.set_destination_enabled(a, true));
    CHECK(sound.playing(a));
    CHECK(host.is_open(QStringLiteral("out-main")));
    CHECK(host.outputs_sending_audio() == QStringList{QStringLiteral("out-main")});
    CHECK(row().value(QStringLiteral("soundPlaying")).toBool());
    CHECK_FALSE(row().value(QStringLiteral("missing")).toBool());

    // Late, and on one channel: it plays again so.
    const seventhslide::audio::SoundLayout late{.first_channel = 1, .channels = 1, .delay_ms = 40};
    REQUIRE(host.set_destination_sound_layout(a, late));
    CHECK(sound.find(a).sound == late);
    CHECK(sound.playing(a));

    // Unplugged, it stays on, silent, and is said to be missing.
    const auto seen = watch.generation();
    plugged = false;
    host.stop_sound_devices_for_tests();
    REQUIRE(wait_until([&] { return watch.generation() > seen && !sound.playing(a); }));
    CHECK(sound.find(a).enabled);
    CHECK(row().value(QStringLiteral("missing")).toBool());
    CHECK(host.outputs_sending_audio().isEmpty());
    // Back, and tried again: it plays.
    plugged = true;
    REQUIRE(wait_until([&] { return watch.find(device.toStdString()).has_value(); }));
    host.retry_sounds();
    CHECK(sound.playing(a));
    CHECK_FALSE(row().value(QStringLiteral("missing")).toBool());

    // It always has a device, and its sound is always on.
    CHECK_FALSE(host.set_destination_target(a, {}));
    CHECK_FALSE(host.last_error().isEmpty());
    CHECK(sound.find(a).target_key == device);
    CHECK_FALSE(host.set_destination_audio(a, false));
    CHECK_FALSE(host.set_destination_target(QStringLiteral("nope"), device));

    host.shutdown();
    CHECK_FALSE(sound.playing(a));
}

TEST_CASE("A sound device destination's copy is on a device no destination has, on or off",
          "[render][audio][destinations]")
{
    const seventhslide::audio::DeviceWatch watch(
        [] {
            return std::vector<seventhslide::audio::DeviceInfo>{
                {"hdmi", "HDMI"}, {"desk", "Desk"}, {"usb", "USB"}, {"line", "Line"}};
        },
        std::chrono::milliseconds(10));
    REQUIRE(seventhslide::test::wait_until([&watch] { return watch.generation() > 0; }));
    OutputWindowHost host;
    host.set_device_watch(&watch);
    host.replace_destinations(nlohmann::json::array({
        destination_record("d", "display", {{"audio_device", "hdmi"}}),
        destination_record("a", "audio", {{"key", "desk"}, {"label", "Desk"}}),
    }));
    const auto copy_of_a = [&host] {
        return host.registry().find(host.duplicate_destination(QStringLiteral("a")))->label;
    };
    CHECK(copy_of_a() == QStringLiteral("USB"));
    CHECK(copy_of_a() == QStringLiteral("Line"));
    // With none left, its source's.
    CHECK(copy_of_a() == QStringLiteral("Desk"));
}

TEST_CASE("A sound device plays one destination's sound, whatever its kind",
          "[render][audio][destinations]")
{
    SoundHost sound;
    auto& host = sound.host;
    const QString device = sound.device;

    // With no watch, none is picked for it: with no device it plays nowhere.
    const QString a = added_destination(host, QStringLiteral("out-main"), QStringLiteral("audio"));
    const QString b = added_destination(host, QStringLiteral("out-main"), QStringLiteral("audio"));
    CHECK(sound.find(a).target_key.isEmpty());
    CHECK_FALSE(host.set_destination_enabled(a, true));
    CHECK_FALSE(host.last_error().isEmpty());
    CHECK_FALSE(sound.find(a).enabled);

    // Two on one device: the one switched on last plays.
    REQUIRE(host.set_destination_target(a, device));
    REQUIRE(host.set_destination_target(b, device));
    REQUIRE(host.set_destination_enabled(a, true));
    REQUIRE(host.set_destination_enabled(b, true));
    CHECK_FALSE(sound.find(a).enabled);
    CHECK(sound.find(b).enabled);
    CHECK_FALSE(sound.playing(a));
    CHECK(sound.playing(b));

    // A display's Sound takes it from a sound device destination...
    const QString d = added_destination(host, QStringLiteral("out-main"), QStringLiteral("display"));
    REQUIRE(host.set_destination_audio_device(d, device));
    CHECK_FALSE(sound.find(b).enabled);
    CHECK_FALSE(sound.playing(b));
    CHECK(sound.find(d).audio_device == device);
    // ...a window's from a display's, which is then none...
    const QString w = added_destination(host, QStringLiteral("out-main"), QStringLiteral("window"));
    CHECK_FALSE(host.set_destination_target(w, device));
    REQUIRE(host.set_destination_audio_device(w, device));
    CHECK(sound.find(d).audio_device.isEmpty());
    CHECK(sound.find(w).audio_device == device);
    // ...and a sound device destination switched on takes it back.
    REQUIRE(host.set_destination_enabled(a, true));
    CHECK(sound.find(a).enabled);
    CHECK(sound.find(w).audio_device.isEmpty());
    CHECK(sound.playing(a));
    CHECK(host.last_error().isEmpty());
}

TEST_CASE("A display's sound comes back with its window when its screen does, as it was laid out",
          "[render][audio][window]")
{
    SoundHost sound;
    auto& host = sound.host;
    QScreen* screen = QGuiApplication::primaryScreen();
    REQUIRE(screen != nullptr);
    const QString d = added_destination(host, QStringLiteral("out-main"), QStringLiteral("display"));
    REQUIRE(host.set_destination_audio_device(d, sound.device));
    const seventhslide::audio::SoundLayout layout{.mono = true, .delay_ms = 120};
    REQUIRE(host.set_destination_sound_layout(d, layout));
    REQUIRE(host.set_destination_enabled(d, true));
    REQUIRE(sound.playing(d));

    // Its screen unplugged: the window closes, and its sound with it.
    REQUIRE(QMetaObject::invokeMethod(&host, "on_screen_removed", Qt::DirectConnection,
                                      Q_ARG(QScreen*, screen)));
    CHECK_FALSE(sound.playing(d));
    // Back: the window opens again, and its sound plays, laid out as before.
    REQUIRE(QMetaObject::invokeMethod(&host, "on_screen_added", Qt::DirectConnection,
                                      Q_ARG(QScreen*, screen)));
    CHECK(sound.playing(d));
    CHECK(host.registry().find(d)->sound == layout.normalized());
}

TEST_CASE("A destination's part comes back with its record, and its window is given it",
          "[render][destinations]")
{
    REQUIRE_FALSE(QGuiApplication::screens().isEmpty());

    // As a library's destinations.json, or a signage machine's records, are
    // loaded: a window showing the left quarter, blended at its right.
    OutputWindowHost host;
    const QString out = QStringLiteral("out-main");
    host.replace_destinations(nlohmann::json::array({destination_record(
        "w", "window",
        {{"enabled", true},
         {"region", {{"left", 0.0}, {"top", 0.0}, {"right", 0.25}, {"bottom", 1.0}}},
         {"blend", {{"right", 0.05}}}})}));
    const seventhslide::render::Destination* dest = host.registry().find(QStringLiteral("w"));
    REQUIRE(dest != nullptr);
    CHECK(dest->part.view().region == seventhslide::render::CanvasRegion{.right = 0.25});
    CHECK(dest->part.view().blend.right == 0.05);

    host.present(out, seventhslide::scene::share_frame(color_frame("#2060c0")));
    host.restore();
    QPointer<seventhslide::render::OutputWindow> win = host.window(out);
    REQUIRE(win != nullptr);
    const QImage shown = win->snapshot();
    auto* presenter = win->presenter();
    REQUIRE(presenter != nullptr);
    // The part the record names, not just whatever was read from it.
    const seventhslide::render::OutputView named{.region = {.right = 0.25},
                                                 .blend = {.right = 0.05}};
    CHECK(shown == presenter->surface(shown.size(), Qt::black, named));
    CHECK(shown != presenter->surface(shown.size(), Qt::black));
}

TEST_CASE("Live off stops every destination but those that ignore it, and keeps them enabled",
          "[render][destinations][live]")
{
    OutputWindowHost host;
    const QString out = QStringLiteral("out-main");
    const QString dest = seventhslide::test::open_on_first_display(host, out);
    const auto enabled = [&] { return host.registry().find(dest)->enabled; };
    REQUIRE(host.live());
    CHECK(host.live_off_stops_any());

    QSignalSpy switched(&host, &OutputWindowHost::changed);
    host.set_live(false);
    CHECK(switched.count() == 1);
    host.set_live(false);
    CHECK(switched.count() == 1);
    CHECK_FALSE(host.is_open(out));
    CHECK(enabled());
    CHECK_FALSE(host.live_off_stops_any());
    // Nothing opens while it is off: not a restore, not an edit.
    host.restore();
    CHECK_FALSE(host.is_open(out));
    REQUIRE(host.set_destination_enabled(dest, true));
    CHECK_FALSE(host.is_open(out));

    // One that ignores Live starts at once, and stops when it follows it again.
    REQUIRE(host.set_destination_ignore_live(dest, true));
    CHECK(host.is_open(out));
    REQUIRE(host.set_destination_ignore_live(dest, false));
    CHECK_FALSE(host.is_open(out));
    CHECK(enabled());

    // On opens nothing by itself; the restore after it does.
    host.set_live(true);
    CHECK_FALSE(host.is_open(out));
    host.restore();
    CHECK(host.is_open(out));

    // Ignoring Live, it sends through Live off, and turning Live off would
    // stop nothing.
    REQUIRE(host.set_destination_ignore_live(dest, true));
    CHECK(host.is_open(out));
    CHECK_FALSE(host.live_off_stops_any());
    host.set_live(false);
    CHECK(host.is_open(out));
}

TEST_CASE("A display enabled while Live is off takes its screen from another output's",
          "[render][destinations][live]")
{
    OutputWindowHost host;
    host.set_live(false);
    const QString screen = seventhslide::test::first_display_key(host);
    const QString main = added_destination(host, QStringLiteral("out-main"), QStringLiteral("display"));
    const QString stage = added_destination(host, QStringLiteral("Stage"), QStringLiteral("display"));
    for (const QString& id : {main, stage}) {
        REQUIRE(host.set_destination_target(id, screen));
        REQUIRE(host.set_destination_enabled(id, true));
    }
    // The last one enabled has the screen; the other is switched off, as it
    // would have been with Live on.
    CHECK_FALSE(host.registry().find(main)->enabled);
    CHECK(host.registry().find(stage)->enabled);

    host.set_live(true);
    host.restore();
    CHECK(host.is_open(QStringLiteral("Stage")));
    CHECK_FALSE(host.is_open(QStringLiteral("out-main")));
}

TEST_CASE("OutputWindowHost lists every kind of destination from its record",
          "[render][destinations]")
{
    // Records load whatever the hardware, so each kind's row can be checked
    // here without a card, an NDI runtime or a loopback device. None of these
    // targets exists.
    const auto display = destination_record(
        "d", "display", {{"key", "serial:nope"}, {"label", "HDMI-1"}, {"bounds", "0,0,1920,1080"}});
    const auto ndi = destination_record("n", "ndi", {{"key", "Stage Left"}, {"alpha", true}, {"audio", false}});
    const auto bmd = destination_record(
        "b", "bmd",
        {{"key", "dev-1"}, {"label", "DeckLink Mini"}, {"mode", "Hi59"}, {"ignore_live", true}});
    const auto vcam = destination_record("v", "vcam", {{"key", "/dev/video99"}, {"label", "Cam"}});
    // Enabled on the screen "d" names, for another output: "d" reports it.
    const auto rival = destination_record(
        "r", "display",
        {{"output", "stage"}, {"key", "serial:nope"}, {"enabled", true}, {"name", "Foldback"}});
    // A desktop window, where it was left.
    const auto window = destination_record(
        "w", "window", {{"bounds", "100,120,640,360"}, {"audio_device", "hdmi-2"}});
    // A sound device, its sound on one channel late; mono has no meaning
    // there. The device is not plugged in, but no watch says so.
    const auto sound = destination_record(
        "a", "audio",
        {{"key", "alsa_output.usb"},
         {"label", "Scarlett 2i2"},
         {"sound", {{"first", 2}, {"channels", 1}, {"mono", true}, {"delay_ms", 40}}}});

    // No such kind (a newer version's, or a hand edit): left out.
    const auto unknown = destination_record("x", "hologram", {{"key", "k"}, {"enabled", true}});

    OutputWindowHost host;
    host.replace_destinations(
        nlohmann::json::array({display, ndi, bmd, vcam, rival, window, sound, unknown}));

    const auto rows = seventhslide::app::destination_rows(host, QStringLiteral("out-main"));
    REQUIRE(rows.size() == 6);
    const auto d = rows[0].toMap();
    const auto n = rows[1].toMap();
    const auto b = rows[2].toMap();
    const auto v = rows[3].toMap();
    const auto w = rows[4].toMap();
    const auto keys = [](const QVariantMap& m) {
        auto list = m.keys();
        list.sort();
        return list;
    };
    // The fields every row has, plus ``extra``, sorted as ``keys`` sorts.
    const auto fields = [](const char* extra) {
        auto list = QStringLiteral("alpha,audio,audioCapable,closed,conflictOutput,enabled,frameRate,icon,id,"
                                   "ignoreLive,label,live,maxHeight,missing,name,rotation,screenLabel,sizable,"
                                   "soundAloneCapable,targetKey,type,video")
                        .split(QLatin1Char(','));
        if (*extra != 0) {
            list += QString::fromUtf8(extra).split(QLatin1Char(','));
        }
        list.sort();
        return list;
    };
    const auto holds = [](const QVariantMap& row, const QVariantMap& want) {
        for (const auto& [key, value] : want.asKeyValueRange()) {
            INFO(row.value("type").toString().toStdString() << " " << key.toStdString());
            CHECK(row.value(key) == value);
        }
    };

    REQUIRE(keys(d) == fields("audioDevice,deviceChannels,part,sound,soundFits,soundPlaying"));
    // A record that does not say has its sound on.
    holds(d, {{"type", "display"}, {"name", "Display 1"}, {"screenLabel", "HDMI-1"}, {"missing", true},
              {"conflictOutput", "stage"}, {"audio", true}, {"audioCapable", false}});

    REQUIRE(keys(n) == fields("part,receivers,solidKey"));
    holds(n, {{"name", "NDI 1"}, {"screenLabel", "Stage Left"}, {"alpha", true}, {"audio", false},
              {"missing", !seventhslide::render::ndi_runtime_available()}, {"receivers", -1},
              {"solidKey", false}, {"conflictOutput", ""}});

    REQUIRE(keys(b)
            == fields("bmdKeying,bmdProblem,keying,modeKey,modeName,part,premultiplied,solidKey"));
    // A record that does not say is not keyed, its fill is shaped and its
    // sound is on.
    holds(b, {{"name", "Blackmagic 1"}, {"screenLabel", "DeckLink Mini"}, {"missing", true},
              {"modeKey", "Hi59"}, {"modeName", ""}, {"keying", false}, {"bmdKeying", "off"},
              {"premultiplied", true}, {"ignoreLive", true}, {"audio", true}, {"audioCapable", true}});
    // Its sound can be turned off with no card attached. A virtual camera's
    // can be where PipeWire gives it a microphone; a display's never (it has a
    // sound device).
    REQUIRE(host.set_destination_audio(QStringLiteral("b"), false));
    REQUIRE_FALSE(seventhslide::app::destination_rows(host, QStringLiteral("out-main"))[2]
                      .toMap().value(QStringLiteral("audio")).toBool());
    REQUIRE(host.set_destination_audio(QStringLiteral("b"), true));
    const bool vcam_sound =
        seventhslide::render::destination_kind_carries_audio(seventhslide::render::DestinationKind::Vcam);
    REQUIRE(host.set_destination_audio(QStringLiteral("v"), false) == vcam_sound);
    REQUIRE(seventhslide::app::destination_rows(host, QStringLiteral("out-main"))[3].toMap()
                .value(QStringLiteral("audioCapable")).toBool()
            == vcam_sound);
    REQUIRE_FALSE(host.set_destination_audio(QStringLiteral("d"), false));

    REQUIRE(keys(v) == fields("part"));
    holds(v, {{"name", "Virtual camera 1"}, {"screenLabel", "/dev/video99"}, {"missing", true}});

    // A window has its own sound device, as a display does, and nothing to
    // be missing. Its record does not say it keeps its shape: it does not.
    REQUIRE(keys(w) == fields("audioDevice,deviceChannels,keepAspect,part,sound,soundFits,soundPlaying"));
    holds(w, {{"keepAspect", false}, {"name", "Window 1"}, {"type", "window"}, {"audioDevice", "hdmi-2"},
              {"missing", false}, {"sizable", true}, {"audioCapable", false}});
    REQUIRE(host.registry().find(QStringLiteral("w"))->bounds == QStringLiteral("100,120,640,360"));

    // A sound device: its sound alone, always on, where it lands on the device.
    const auto a = rows[5].toMap();
    REQUIRE(keys(a) == fields("deviceChannels,sound,soundFits,soundPlaying"));
    holds(a, {{"name", "Sound device 1"}, {"screenLabel", "Scarlett 2i2"}, {"targetKey", "alsa_output.usb"},
              {"missing", false}, {"video", false}, {"audio", true}, {"audioCapable", false},
              {"sizable", false}, {"soundAloneCapable", false}, {"soundPlaying", false}});
    REQUIRE(a.value(QStringLiteral("sound")).toMap()
            == QVariantMap{{QStringLiteral("first"), 2},
                           {QStringLiteral("channels"), 1},
                           {QStringLiteral("mono"), false},
                           {QStringLiteral("delayMs"), 40}});
    // A display with its sound as it plays unless changed keeps no layout.
    REQUIRE_FALSE(host.destination_records()[0].contains("sound"));

    // The rival names no conflict of its own: "d" is not enabled.
    const auto stage = seventhslide::app::destination_rows(host, QStringLiteral("stage"));
    REQUIRE(stage.size() == 1);
    REQUIRE(stage[0].toMap().value(QStringLiteral("name")).toString() == QStringLiteral("Foldback"));
    REQUIRE(stage[0].toMap().value(QStringLiteral("conflictOutput")).toString().isEmpty());

    // And every kind goes back out as it came in.
    OutputWindowHost reloaded;
    reloaded.replace_destinations(host.destination_records());
    REQUIRE(seventhslide::app::destination_rows(reloaded) == seventhslide::app::destination_rows(host));
    REQUIRE(reloaded.destination_records() == host.destination_records());
}

// An audience window draws its output's shared presentation, as NDI, Blackmagic
// and virtual cameras do, so a window and an NDI feed of one output agree about
// whether a transition ran.
TEST_CASE("An audience window shows its output's presenter mid-transition", "[render][window][fade]")
{
    OutputWindowHost host;
    seventhslide::test::open_on_first_display(host, QStringLiteral("out-main"));
    auto* win = host.window(QStringLiteral("out-main"));
    REQUIRE(win != nullptr);

    SceneFrame frame = color_frame("#ff0000");
    frame.background_transition = seventhslide::model::transition_from_fade(true, 500);
    host.present(QStringLiteral("out-main"), seventhslide::scene::share_frame(frame));
    frame.background.color = "#0000ff";
    host.present(QStringLiteral("out-main"), seventhslide::scene::share_frame(frame));

    seventhslide::render::ScenePresenter* presenter = win->presenter();
    REQUIRE(presenter != nullptr);
    REQUIRE(presenter->is_fading());
    presenter->set_fade_progress_for_test(0.5);
    win->presentation_changed();  // what the host does on every present

    // The presenter's worker paints it; the window shows it when it comes.
    const auto centre = [win] { return seventhslide::test::centre(win->grabWindow()).rgb(); };
    (void)QTest::qWaitFor([&] { return qRed(centre()) > 30 && qBlue(centre()) > 30; }, 3000);
    const QRgb mid = centre();
    INFO("centre " << qRed(mid) << " " << qGreen(mid) << " " << qBlue(mid));
    // Half way: both colours on screen. A window fading on its own clock
    // (still at the start) would show red only.
    CHECK(qRed(mid) > 30);
    CHECK(qBlue(mid) > 30);

    // The presenter finishing is the window finishing, whatever its own clock
    // would say (it would still be early in a 500 ms fade here).
    presenter->set_fade_progress_for_test(1.0);
    win->presentation_changed();
    (void)QTest::qWaitFor([&] { return qRed(centre()) < 30; }, 3000);
    const QRgb end = centre();
    INFO("settled centre " << qRed(end) << " " << qGreen(end) << " " << qBlue(end));
    CHECK(qBlue(end) > 150);
    CHECK(qRed(end) < 30);
}

TEST_CASE("Closing an audience window leaves its destination on", "[render][window]")
{
    OutputWindowHost host;
    const QString out = QStringLiteral("out-main");
    const QString dest = seventhslide::test::open_on_first_display(host, out);
    QPointer<seventhslide::render::OutputWindow> win = host.window(out);
    REQUIRE(win != nullptr);

    bool off_first = false;
    SECTION("by Escape")
    {
        // The window is deleted once its key event has been delivered, never
        // during it: Qt is still using it then.
        QTest::keyClick(win.data(), Qt::Key_Escape);
        REQUIRE_FALSE(host.is_open(out));
        REQUIRE(host.window(out) == nullptr);
    }
    SECTION("from outside, as Alt+F4 does")
    {
        // Refused there and then; the host takes it down on the next pass.
        CHECK_FALSE(win->close());
        REQUIRE(QTest::qWaitFor([&] { return !host.is_open(out); }, 2000));
        off_first = true;
    }
    flush_deferred_deletes();
    REQUIRE(win == nullptr);
    // The destination is only closed: still listed, and still on.
    const auto rows = seventhslide::app::destination_rows(host, out);
    REQUIRE(rows.size() == 1);
    CHECK(rows.front().toMap().value(QStringLiteral("enabled")).toBool());
    CHECK(rows.front().toMap().value(QStringLiteral("closed")).toBool());
    CHECK(host.is_closed(dest));
    // Switched on, whether it was switched off first or not, it opens.
    if (off_first) {
        REQUIRE(host.set_destination_enabled(dest, false));
    }
    REQUIRE(host.set_destination_enabled(dest, true));
    REQUIRE(host.is_open(out));
    CHECK_FALSE(host.is_closed(dest));
}

// A window closed stays closed through what reopens the others (a restore:
// a screen added, Live turned on for another reason), until Live goes off
// and on again; one that ignores Live waits for its own switch.
TEST_CASE("A window closed comes back with Live, unless it ignores Live", "[render][window][live]")
{
    OutputWindowHost host;
    const QString out = QStringLiteral("out-main");
    const QString dest = seventhslide::test::open_on_first_display(host, out);
    QTest::keyClick(host.window(out), Qt::Key_Escape);
    REQUIRE_FALSE(host.is_open(out));

    host.restore();
    CHECK_FALSE(host.is_open(out));

    host.set_live(false);
    host.set_live(true);
    host.restore();
    CHECK(host.is_open(out));

    REQUIRE(host.set_destination_ignore_live(dest, true));
    QTest::keyClick(host.window(out), Qt::Key_Escape);
    REQUIRE_FALSE(host.is_open(out));
    host.set_live(false);
    host.set_live(true);
    host.restore();
    CHECK_FALSE(host.is_open(out));
    CHECK(host.is_closed(dest));

    // Its output switched off and on brings it back too.
    host.set_outputs_off({out});
    host.set_outputs_off({});
    host.restore();
    CHECK(host.is_open(out));
}

TEST_CASE("A window destination opens on the desktop where it was left", "[render][window]")
{
    REQUIRE_FALSE(QGuiApplication::screens().isEmpty());

    OutputWindowHost host;
    const QString out = QStringLiteral("out-main");
    const QString id = added_destination(host, out, QStringLiteral("window"));
    REQUIRE(host.registry().find(id)->name == QStringLiteral("Window 1"));
    REQUIRE(host.set_destination_enabled(id, true));
    QPointer<seventhslide::render::OutputWindow> win = host.window(out);
    REQUIRE(win != nullptr);
    CHECK(win->desktop());
    // A window claims no screen: a display destination can still take one.
    CHECK(host.open_screens().isEmpty());
    const auto rows = seventhslide::app::destination_rows(host, out);
    REQUIRE(rows.size() == 1);
    CHECK(rows.front().toMap().value(QStringLiteral("live")).toBool());
    CHECK_FALSE(rows.front().toMap().value(QStringLiteral("missing")).toBool());

    // Moved and resized, its place is kept, and saved once it settles.
    QSignalSpy edited(&host, &OutputWindowHost::destinationsEdited);
    const QRect avail = QGuiApplication::primaryScreen()->availableGeometry();
    const QRect place(avail.x() + 40, avail.y() + 50, 400, 225);
    win->setGeometry(place);
    REQUIRE(QTest::qWaitFor([&] { return edited.count() > 0; }, 3000));
    QString kept = host.registry().find(id)->bounds;
    CHECK_FALSE(kept.isEmpty());

    // Moved again just before its library closes: saved there and then.
    const int saves = edited.count();
    win->setGeometry(place.translated(30, 20));
    REQUIRE(QTest::qWaitFor([&] { return host.registry().find(id)->bounds != kept; }, 2000));
    host.flush_edits();
    CHECK(edited.count() == saves + 1);
    // Nothing left to announce.
    host.flush_edits();
    CHECK(edited.count() == saves + 1);
    kept = host.registry().find(id)->bounds;

    // Two windows of one output are fine: neither takes the other's place.
    const QString second = added_destination(host, out, QStringLiteral("window"));
    REQUIRE(host.set_destination_enabled(second, true));
    CHECK(host.registry().find(id)->enabled);

    // Closed, it stays on; reopened, it is where it was.
    win->close();
    REQUIRE(QTest::qWaitFor([&] { return host.is_closed(id); }, 2000));
    CHECK(host.registry().find(id)->enabled);
    REQUIRE(host.set_destination_enabled(id, true));
    flush_deferred_deletes();
    CHECK(host.registry().find(id)->bounds == kept);
}

TEST_CASE("A Blackmagic destination keeps how it keys, and only it has a keyer",
          "[render][bmd]")
{
    // Records load without a card or driver.
    OutputWindowHost host;
    host.replace_destinations(nlohmann::json::array(
        {destination_record("b", "bmd", {{"key", "k"}}), destination_record("n", "ndi", {{"key", "k"}})}));
    const QString bmd = QStringLiteral("b");
    const QString ndi = QStringLiteral("n");

    REQUIRE(host.set_destination_keying(bmd, true, true));
    REQUIRE(host.set_destination_premultiplied(bmd, false));
    const auto* d = host.registry().find(bmd);
    REQUIRE(d != nullptr);
    CHECK(d->alpha);
    CHECK(d->external_key);
    CHECK_FALSE(d->premultiplied);

    REQUIRE(host.set_destination_keying(bmd, true, false));
    CHECK(d->alpha);
    CHECK_FALSE(d->external_key);

    // As the menu names it. Off keeps the kind, for when it is turned on again.
    using seventhslide::app::bmd_keying_from_name;
    using seventhslide::app::bmd_keying_name;
    seventhslide::render::Destination keyed = *host.registry().find(bmd);
    keyed.external_key = true;
    CHECK(bmd_keying_name(keyed) == QStringLiteral("external"));
    const auto off = bmd_keying_from_name(QStringLiteral("off"), keyed);
    REQUIRE(off);
    CHECK_FALSE(off->alpha);
    CHECK(off->external);
    const auto internal = bmd_keying_from_name(QStringLiteral("internal"), keyed);
    REQUIRE(internal);
    CHECK(internal->alpha);
    CHECK_FALSE(internal->external);
    CHECK_FALSE(bmd_keying_from_name(QStringLiteral("on"), keyed));
    keyed.alpha = false;
    CHECK(bmd_keying_name(keyed) == QStringLiteral("off"));

    // NDI's transparency is its own; it has no keyer to choose.
    CHECK_FALSE(host.set_destination_keying(ndi, true, true));
    CHECK(host.last_error() == QStringLiteral("Only a Blackmagic destination has a keyer."));
    CHECK_FALSE(host.set_destination_premultiplied(ndi, false));
    CHECK_FALSE(host.registry().find(ndi)->alpha);
}

TEST_CASE("A window destination showing part of its output keeps the part's shape",
          "[render][window][destinations]")
{
    REQUIRE_FALSE(QGuiApplication::screens().isEmpty());

    OutputWindowHost host;
    const QString out = QStringLiteral("out-main");
    host.present(out, seventhslide::scene::share_frame(color_frame("#000000")));

    const QString id = added_destination(host, out, QStringLiteral("window"));
    REQUIRE(host.registry().find(id)->keep_aspect);
    REQUIRE(host.set_destination_enabled(id, true));
    QPointer<seventhslide::render::OutputWindow> win = host.window(out);
    REQUIRE(win != nullptr);
    const QRect avail = win->screen()->availableGeometry();
    win->setGeometry(QRect(avail.x() + 20, avail.y() + 20, 300, 169));

    // The left quarter across, all the way down: 480x1080, 4:9.
    using seventhslide::render::OutputPart;
    using seventhslide::render::PartShown;
    const OutputPart quarter{.shown = PartShown::Grid, .grid = {.columns = 4, .rows = 1}};
    const QSignalSpy edited(&host, &OutputWindowHost::destinationsEdited);
    REQUIRE(host.set_destination_part(id, quarter));
    CHECK(edited.count() == 1);
    CHECK(host.window(out) == win);
    CHECK(std::abs(win->width() * 9 - win->height() * 4) < 9);
    CHECK(win->height() <= avail.height());
    // The same again changes nothing.
    REQUIRE(host.set_destination_part(id, quarter));
    CHECK(edited.count() == 1);
    // On its side, the part is too, and each is kept as the other changes.
    REQUIRE(host.set_destination_rotation(id, 90));
    CHECK(host.registry().find(id)->part == quarter);
    CHECK(std::abs(win->width() * 4 - win->height() * 9) < 9);
    REQUIRE(host.set_destination_part(id, {}));
    CHECK(host.registry().find(id)->rotation == 90);
    CHECK(std::abs(win->width() * 16 - win->height() * 9) < 16);
    // All of it upright is the output's shape again.
    REQUIRE(host.set_destination_rotation(id, 0));
    CHECK(std::abs(win->width() * 9 - win->height() * 16) < 16);

    // A sound device shows nothing.
    const QString sound = added_destination(host, out, QStringLiteral("audio"));
    CHECK_FALSE(host.set_destination_part(sound, quarter));
    CHECK_FALSE(host.last_error().isEmpty());
}

TEST_CASE("A window destination keeps its output's shape", "[render][window]")
{
    REQUIRE_FALSE(QGuiApplication::screens().isEmpty());

    OutputWindowHost host;
    const QString out = QStringLiteral("out-main");
    const auto present = [&](int w, int h) {
        SceneFrame frame{.output_id = out.toStdString(), .canvas_width = w, .canvas_height = h,
                         .mode = SceneMode::Song};
        host.present(out, seventhslide::scene::share_frame(frame));
    };
    present(1920, 1080);

    // A new one keeps it; only a window can.
    const QString id = added_destination(host, out, QStringLiteral("window"));
    CHECK(host.registry().find(id)->keep_aspect);
    const QString display = added_destination(host, out, QStringLiteral("display"));
    CHECK_FALSE(host.set_destination_keep_aspect(display, true));
    CHECK_FALSE(host.last_error().isEmpty());

    REQUIRE(host.set_destination_keep_aspect(id, false));
    REQUIRE(host.set_destination_enabled(id, true));
    QPointer<seventhslide::render::OutputWindow> win = host.window(out);
    REQUIRE(win != nullptr);
    const QRect avail = win->screen()->availableGeometry();
    const QRect square(avail.x() + 20, avail.y() + 20, 300, 300);
    win->setGeometry(square);
    CHECK(win->geometry() == square);

    // Turned on, it takes the output's shape at its width; the place is kept.
    REQUIRE(host.set_destination_keep_aspect(id, true));
    CHECK(win->geometry() == QRect(square.topLeft(), QSize(300, 169)));
    REQUIRE(QTest::qWaitFor(
        [&] { return host.registry().find(id)->bounds == QStringLiteral("%1,%2,300,169")
                                                              .arg(square.x())
                                                              .arg(square.y()); },
        3000));

    // The output's shape changes: so does the window's, within its screen.
    present(1080, 1920);
    CHECK(std::abs(win->width() * 16 - win->height() * 9) < 16);
    CHECK(win->height() <= avail.height());
    CHECK(win->geometry().bottom() <= avail.bottom());

    // Turned, it is turned with its picture, and back to as it was.
    const QSize upright = win->size();
    REQUIRE(host.set_destination_rotation(id, 90));
    CHECK(std::abs(win->width() * 9 - win->height() * 16) < 16);
    CHECK(win->width() == upright.height());
    CHECK(win->geometry().right() <= avail.right());
    REQUIRE(host.set_destination_rotation(id, 0));
    CHECK(std::abs(win->width() - upright.width()) <= 1);
    CHECK(std::abs(win->height() - upright.height()) <= 1);

    // Off, it is left as it is.
    const QRect tall = win->geometry();
    REQUIRE(host.set_destination_keep_aspect(id, false));
    present(1920, 1080);
    CHECK(win->geometry() == tall);
}

TEST_CASE("A desktop window opens where it was left while it can be reached", "[render][window]")
{
    using seventhslide::render::desktop_window_geometry;
    const QRect home(0, 0, 1920, 1080);
    const QList<QRect> screens{home, QRect(1920, 0, 1280, 1024)};

    // Kept, on either screen.
    CHECK(desktop_window_geometry(QStringLiteral("100,120,640,360"), {1920, 1080}, screens, home)
          == QRect(100, 120, 640, 360));
    CHECK(desktop_window_geometry(QStringLiteral("2000,40,640,360"), {1920, 1080}, screens, home)
          == QRect(2000, 40, 640, 360));
    // Off every screen (one unplugged), or nothing kept: a new one in the
    // middle of the operator's screen, in the canvas's shape.
    const QRect fresh(480, 270, 960, 540);
    CHECK(desktop_window_geometry(QStringLiteral("5000,40,640,360"), {1920, 1080}, screens, home)
          == fresh);
    CHECK(desktop_window_geometry(QString(), {1920, 1080}, screens, home) == fresh);
    CHECK(desktop_window_geometry(QStringLiteral("nonsense"), {1920, 1080}, screens, home) == fresh);
    // Only its bottom edge showing: its title bar is out of reach.
    CHECK(desktop_window_geometry(QStringLiteral("100,-340,640,360"), {1920, 1080}, screens, home)
          == fresh);
    // Left larger than the screen it is on now (sized on a 4K monitor): as
    // large as that screen, where it was.
    CHECK(desktop_window_geometry(QStringLiteral("2000,0,3840,2160"), {1920, 1080}, screens, home)
          == QRect(2000, 0, 1280, 1024));
    // A tall canvas stays within half the screen's height.
    const QRect tall = desktop_window_geometry(QString(), {1080, 1920}, screens, home);
    CHECK(tall.height() == 540);
    CHECK(tall.width() == 303);
}

// Quitting, Qt asks every window to close and stops quitting if one will
// not: the audience windows go first, and their destinations stay on, so
// they open again at the next start.
TEST_CASE("Quitting closes the audience windows and keeps their destinations on", "[render][window]")
{
    OutputWindowHost host;
    seventhslide::test::open_on_first_display(host, QStringLiteral("out-main"));

    QEvent quit(QEvent::Quit);
    // Only the filter's part: the test's application must not quit.
    REQUIRE_FALSE(host.eventFilter(QCoreApplication::instance(), &quit));
    CHECK_FALSE(host.is_open(QStringLiteral("out-main")));
    flush_deferred_deletes();
    const auto rows = seventhslide::app::destination_rows(host, QStringLiteral("out-main"));
    REQUIRE(rows.size() == 1);
    CHECK(rows.front().toMap().value(QStringLiteral("enabled")).toBool());
}

// A window's texture keeps its image until it is replaced, so the presenter
// paints the next frame into a spare buffer rather than copy the held one.
TEST_CASE("A window's changed frames reuse the presenter's buffers", "[render][window]")
{
    OutputWindowHost host;
    seventhslide::test::open_on_first_display(host, QStringLiteral("out-main"));
    auto* win = host.window(QStringLiteral("out-main"));
    REQUIRE(win != nullptr);

    auto frame = plain_frame(SceneMode::Song, 1920, 1080);
    frame.output_id = "out-main";
    frame.background.type = seventhslide::layout::BackgroundType::Image;  // one surface shape throughout

    std::set<const uchar*> buffers;
    for (int i = 0; i < 6; ++i) {
        frame.background.image = "/static/images/frame" + std::to_string(i) + ".png";
        host.present(QStringLiteral("out-main"), seventhslide::scene::share_frame(frame));
        (void)win->grabWindow();
        // Only the address is kept: holding the image would itself be a hold.
        buffers.insert(win->snapshot().constBits());
    }
    CHECK(buffers.size() <= 2);
}

// A screen is missing only when no screen matches: a record whose serial is
// gone but whose bounds are a screen's is on that screen.
TEST_CASE("A display whose key is gone but whose screen is there is not missing",
          "[render][destinations][screens]")
{
    QScreen* primary = QGuiApplication::primaryScreen();
    REQUIRE(primary != nullptr);
    const std::string bounds =
        seventhslide::render::bounds_text(primary->geometry()).toStdString();
    const std::string own_key =
        seventhslide::render::DeviceCatalog::screen_key(primary).toStdString();

    // No label: the bounds alone find it.
    const nlohmann::json gone{{"id", "gone"}, {"output", "main"}, {"type", "display"},
                              {"key", "serial:gone"}, {"bounds", bounds}, {"enabled", false}};
    const nlohmann::json here{{"id", "here"}, {"output", "stage"}, {"type", "display"},
                              {"key", own_key}, {"bounds", bounds}, {"enabled", false}};
    OutputWindowHost host;
    host.replace_destinations(nlohmann::json::array({gone, here}));

    const seventhslide::render::Destination* d = host.registry().find(QStringLiteral("gone"));
    const seventhslide::render::Destination* e = host.registry().find(QStringLiteral("here"));
    REQUIRE(d != nullptr);
    REQUIRE(e != nullptr);
    CHECK_FALSE(host.devices().target_missing(*d));
    CHECK_FALSE(host.devices().target_missing(*e));
    CHECK(host.devices().target_label(*d) == host.devices().target_label(*e));
}

// Two records that find the same screen (twins told apart only now, or a
// screen found again by its bounds) never open two windows over it.
TEST_CASE("Two outputs' displays on one screen open one window", "[render][destinations][screens]")
{
    QScreen* primary = QGuiApplication::primaryScreen();
    REQUIRE(primary != nullptr);
    const std::string key = seventhslide::render::DeviceCatalog::screen_key(primary).toStdString();
    const std::string bounds =
        seventhslide::render::bounds_text(primary->geometry()).toStdString();

    const nlohmann::json main{{"id", "a"}, {"output", "main"}, {"type", "display"},
                              {"key", key}, {"bounds", bounds}, {"enabled", true}};
    const nlohmann::json stage{{"id", "b"}, {"output", "stage"}, {"type", "display"},
                               {"key", key}, {"bounds", bounds}, {"enabled", true}};
    OutputWindowHost host;
    REQUIRE(host.live());
    host.replace_destinations(nlohmann::json::array({main, stage}));
    host.restore();

    CHECK(host.is_open(QStringLiteral("main")) != host.is_open(QStringLiteral("stage")));
}
