// A destination's format: drawn as its output is, or no taller than a height
// of its own in the same shape, or (NDI) as sound alone. The size rule, what
// the OffscreenSink base does with it (on a sink with no transport, so CI
// needs no runtime), and how the host keeps, checks and applies it.

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include "destination_rows.hpp"
#include "output_host_test_helpers.hpp"
#include "recording_sink.hpp"
#include "test_wait.hpp"

#include <seventhslide/render/destination.hpp>
#include <seventhslide/render/ndi_runtime.hpp>
#include <seventhslide/render/output_window.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QPointer>
#include <QSize>
#include <QString>

using seventhslide::render::OutputWindowHost;
using seventhslide::render::destination_send_size;
using seventhslide::scene::SceneFrame;
using seventhslide::test::destination_record;
using seventhslide::test::RecordingSink;
using seventhslide::test::run_events_for;

namespace {

[[nodiscard]] seventhslide::scene::SharedSceneFrame canvas(int w, int h)
{
    SceneFrame frame{.output_id = "out-main", .canvas_width = w, .canvas_height = h};
    return seventhslide::scene::share_frame(frame);
}

[[nodiscard]] seventhslide::render::Destination destination(const OutputWindowHost& host,
                                                            const char* id)
{
    const auto* d = host.registry().find(QString::fromLatin1(id));
    REQUIRE(d != nullptr);
    return *d;
}

/// A sink whose transport gives 1280x720 whatever it is asked for, as a
/// virtual camera kept at one size does.
class FixedSizeSink final : public RecordingSink {
public:
    int resizes = 0;

protected:
    bool on_start(QSize /*size*/) override
    {
        set_output_size(k_size);
        return true;
    }
    void on_resize(QSize /*size*/) override
    {
        ++resizes;
        set_output_size(k_size);
    }

private:
    static constexpr QSize k_size{1280, 720};
};

}  // namespace

TEST_CASE("A destination is drawn no taller than its limit, in its full shape",
          "[render][destinations]")
{
    const QSize hd(1920, 1080);
    // As it is in full: no limit, or one it already fits.
    CHECK(destination_send_size(hd, 0) == hd);
    CHECK(destination_send_size(hd, 1080) == hd);
    // Never larger: there is nothing more to send.
    CHECK(destination_send_size(hd, 2160) == hd);
    // Smaller, in the same shape, to the nearest even width.
    CHECK(destination_send_size(hd, 720) == QSize(1280, 720));
    CHECK(destination_send_size(hd, 480) == QSize(854, 480));
    // An odd height is evened down.
    CHECK(destination_send_size(hd, 361) == QSize(640, 360));
    // Any shape: portrait, 4:3, an odd screen.
    CHECK(destination_send_size(QSize(1080, 1920), 720) == QSize(406, 720));
    CHECK(destination_send_size(QSize(1024, 768), 360) == QSize(480, 360));
    CHECK(destination_send_size(QSize(1920, 1200), 1080) == QSize(1728, 1080));
    // Nothing to scale, and never under 2.
    CHECK(destination_send_size(QSize(), 720) == QSize());
    CHECK(destination_send_size(hd, 1) == QSize(4, 2));
}

TEST_CASE("A part of an output is sent at its own size, made even by a pixel beside it",
          "[render][destinations]")
{
    using seventhslide::render::part_send_size;
    const QSize hd(1920, 1080);
    CHECK(part_send_size(hd, {}, 0) == hd);
    CHECK(part_send_size(hd, {.region = {.right = 0.5}}, 0) == QSize(960, 1080));
    CHECK(part_send_size(hd, {.region = {.right = 0.5}}, 720) == QSize(640, 720));
    // The second of seven across: 275 pixels.
    CHECK(part_send_size(hd, {.region = {.left = 1.0 / 7, .right = 2.0 / 7}}, 0) == QSize(276, 1080));
    // Turned on its side, its height is what is made even.
    CHECK(part_send_size(hd, {.region = {.left = 1.0 / 7, .right = 2.0 / 7}, .rotation = 90}, 0)
          == QSize(1080, 276));
    CHECK(part_send_size(hd, {.region = {.right = 0.5}, .rotation = 270}, 480) == QSize(540, 480));
    // Nothing is beside all of it.
    CHECK(part_send_size(QSize(1921, 1080), {}, 0) == QSize(1921, 1080));
}

TEST_CASE("An offscreen sink draws no taller than its limit as its canvas changes",
          "[render][offscreen][destinations]")
{
    RecordingSink sink;
    // Before it starts, the transport opens at its own size.
    sink.set_max_height(360);
    REQUIRE(sink.start(QStringLiteral("t"), QSize(1920, 1080)));
    CHECK(sink.output_size() == QSize(640, 360));
    CHECK(sink.last().size() == QSize(640, 360));

    // Each frame's canvas is followed, through the limit.
    sink.present(canvas(1280, 720));
    CHECK(sink.output_size() == QSize(640, 360));
    sink.present(canvas(1024, 768));
    CHECK(sink.output_size() == QSize(480, 360));
    CHECK(sink.last().size() == QSize(480, 360));

    // Lifted on a live sink, it is the canvas's again at once.
    sink.set_max_height(0);
    CHECK(sink.output_size() == QSize(1024, 768));
    CHECK(sink.last().size() == QSize(1024, 768));

    // One it already fits changes nothing.
    sink.set_max_height(1080);
    CHECK(sink.output_size() == QSize(1024, 768));
}

TEST_CASE("A transport that gives another size than asked is asked once for each size",
          "[render][offscreen][destinations]")
{
    FixedSizeSink sink;
    REQUIRE(sink.start(QStringLiteral("t"), QSize(1920, 1080)));
    REQUIRE(sink.output_size() == QSize(1280, 720));

    // From slide to slide on one canvas.
    sink.present(canvas(1920, 1080));
    sink.present(canvas(1920, 1080));
    CHECK(sink.resizes == 0);
    CHECK(sink.last().size() == QSize(1280, 720));

    sink.present(canvas(1024, 768));
    sink.present(canvas(1024, 768));
    CHECK(sink.resizes == 1);

    // Not for the size it has already.
    sink.present(canvas(1280, 720));
    CHECK(sink.resizes == 1);
    // Another wanted meanwhile, the first is asked for again.
    sink.present(canvas(1024, 768));
    CHECK(sink.resizes == 2);
}

TEST_CASE("An offscreen sink with video off draws and delivers nothing",
          "[render][offscreen][destinations]")
{
    SECTION("switched off while live, and back on")
    {
        RecordingSink sink;
        REQUIRE(sink.start(QStringLiteral("t"), QSize(320, 180)));
        REQUIRE(sink.deliveries() > 0);
        sink.set_video_enabled(false);
        const int before = sink.deliveries();
        run_events_for(120);  // past several keepalive ticks
        sink.present(canvas(640, 360));
        CHECK(sink.deliveries() == before);
        CHECK(sink.is_live());

        // Back on: the current picture at once, at the size it has now.
        sink.set_video_enabled(true);
        CHECK(sink.deliveries() > before);
        CHECK(sink.last().size() == QSize(640, 360));
        const int resumed = sink.deliveries();
        run_events_for(120);
        CHECK(sink.deliveries() > resumed);
    }

    SECTION("started with it off")
    {
        RecordingSink sink;
        sink.set_video_enabled(false);
        REQUIRE(sink.start(QStringLiteral("t"), QSize(320, 180)));
        CHECK(sink.is_live());
        run_events_for(120);
        CHECK(sink.deliveries() == 0);
    }
}

TEST_CASE("A destination's format is kept with it, and checked by its kind",
          "[render][destinations]")
{
    OutputWindowHost host;
    host.replace_destinations(nlohmann::json::array({
        destination_record("n", "ndi", {{"audio", false}}),
        destination_record("d", "display"),
        destination_record("b", "bmd"),
        destination_record("v", "vcam"),
    }));
    // As the output is, until changed.
    CHECK(destination(host, "n").max_height == 0);
    CHECK(destination(host, "n").video);

    // Sound alone is the sound: it turns the sound on, and keeps it on.
    REQUIRE(host.set_destination_format(QStringLiteral("n"), 720, false));
    CHECK(destination(host, "n").max_height == 720);
    CHECK_FALSE(destination(host, "n").video);
    CHECK(destination(host, "n").audio);
    CHECK_FALSE(host.set_destination_audio(QStringLiteral("n"), false));
    CHECK_FALSE(host.last_error().isEmpty());
    CHECK(destination(host, "n").audio);

    // A display has a size of its own, but its picture is all it sends.
    REQUIRE(host.set_destination_format(QStringLiteral("d"), 720, true));
    CHECK(destination(host, "d").max_height == 720);
    CHECK_FALSE(host.set_destination_format(QStringLiteral("d"), 720, false));
    CHECK(destination(host, "d").video);
    // A Blackmagic card's video mode decides its size.
    CHECK_FALSE(host.set_destination_format(QStringLiteral("b"), 720, true));
    CHECK(host.set_destination_format(QStringLiteral("b"), 0, true));
    CHECK_FALSE(host.set_destination_format(QStringLiteral("b"), 0, false));
    CHECK(host.set_destination_format(QStringLiteral("v"), 720, true));
    CHECK_FALSE(host.set_destination_format(QStringLiteral("v"), 720, false));
    CHECK_FALSE(host.set_destination_format(QStringLiteral("n"), -1, true));
    CHECK_FALSE(host.set_destination_format(QStringLiteral("nope"), 0, true));

    // Any with a picture can be turned, by quarters.
    CHECK(host.set_destination_rotation(QStringLiteral("b"), 270));
    CHECK(destination(host, "b").rotation == 270);
    CHECK(host.set_destination_rotation(QStringLiteral("n"), 90));
    CHECK_FALSE(host.set_destination_rotation(QStringLiteral("n"), 45));
    CHECK_FALSE(host.set_destination_rotation(QStringLiteral("nope"), 90));
    CHECK(destination(host, "n").rotation == 90);

    // What the list shows.
    const auto row = seventhslide::app::destination_rows(host).front().toMap();
    CHECK(row.value(QStringLiteral("maxHeight")).toInt() == 720);
    CHECK_FALSE(row.value(QStringLiteral("video")).toBool());
    CHECK(row.value(QStringLiteral("rotation")).toInt() == 90);
    CHECK(row.value(QStringLiteral("sizable")).toBool());
    CHECK(row.value(QStringLiteral("soundAloneCapable")).toBool());
}

TEST_CASE("A destination's record keeps its settings under their own keys", "[render][destinations]")
{
    // Each unlike what is read where its key is missing, on a kind that has it.
    const auto given = nlohmann::json::array({
        destination_record("b", "bmd", {{"key", "dev-1"}, {"label", "DeckLink Mini"}, {"mode", "Hi59"},
                                        {"external_key", true}, {"premultiplied", false},
                                        {"audio", false}, {"ignore_live", true}}),
        destination_record("w", "window", {{"bounds", "100,120,640,360"}, {"audio_device", "hdmi-2"},
                                           {"keep_aspect", true}, {"frame_rate", 47.123},
                                           {"rotation", 90},
                                           {"sound", {{"first", 1}, {"channels", 2}, {"mono", true},
                                                      {"delay_ms", 40}}}}),
        destination_record("n", "ndi", {{"name", "Foyer"}, {"alpha", true}, {"video", false},
                                        {"max_height", 720}, {"shows", "grid"},
                                        {"grid", {{"columns", 5}, {"rows", 3}, {"column", 4}, {"row", 1},
                                                  {"overlap_x", 0.03}, {"overlap_y", 0.02},
                                                  {"soft_edges", false}}}}),
        destination_record("s", "srt", {{"stream", {{"mode", "caller"}, {"host", "studio.local"},
                                                    {"port", 9100}, {"preset", "reliable"},
                                                    {"codec", "h264"}, {"bitrate_kbps", 8000},
                                                    {"passphrase", "correct horse battery"}}}}),
        destination_record("r", "rtmp", {{"stream", {{"server", "rtmps://live.example.com/app"},
                                                     {"stream_key", "abcd-efgh"},
                                                     {"bitrate_kbps", 5000}}}}),
        destination_record("m", "record", {{"stream", {{"folder", "/recordings"}, {"file_name", "Sunday"},
                                                       {"format", "mkv"}, {"codec", "h265"},
                                                       {"bitrate_kbps", 20000}}}}),
    });
    OutputWindowHost host;
    host.replace_destinations(given);
    const auto records = host.destination_records();
    REQUIRE(records.size() == given.size());
    for (std::size_t i = 0; i < given.size(); ++i) {
        for (const auto& [key, value] : given[i].items()) {
            INFO(key);
            CHECK(records[i].value(key, nlohmann::json()) == value);
        }
    }
    CHECK(destination(host, "b").external_key);
    CHECK_FALSE(destination(host, "b").premultiplied);
    CHECK(destination(host, "w").keep_aspect);
    CHECK(destination(host, "s").target_key == QStringLiteral("srt://studio.local:9100"));
    CHECK(destination(host, "r").target_key == QStringLiteral("rtmps://live.example.com"));
    CHECK(destination(host, "m").target_key == QStringLiteral("Sunday"));
}

TEST_CASE("A stored format a kind cannot have is read back as it can",
          "[render][destinations]")
{
    OutputWindowHost host;
    host.replace_destinations(nlohmann::json::array({
        // One that does not say its format.
        destination_record("old", "ndi"),
        destination_record("n", "ndi", {{"video", false}, {"audio", false}}),
        destination_record("d", "display", {{"video", false}, {"max_height", 720}}),
        destination_record("b", "bmd", {{"max_height", 720}}),
        destination_record("neg", "vcam", {{"max_height", -5}}),
        // A sound device has no picture, and its sound is always on.
        destination_record("a", "audio", {{"video", true}, {"audio", false}, {"max_height", 720},
                                          {"rotation", 90}}),
    }));
    CHECK(destination(host, "old").max_height == 0);
    CHECK(destination(host, "old").video);
    // Sound alone with its sound off would send nothing.
    CHECK(destination(host, "n").audio);
    CHECK(destination(host, "d").video);
    CHECK(destination(host, "d").max_height == 720);
    CHECK(destination(host, "b").max_height == 0);
    CHECK(destination(host, "neg").max_height == 0);
    CHECK_FALSE(destination(host, "a").video);
    CHECK(destination(host, "a").audio);
    CHECK(destination(host, "a").max_height == 0);
    CHECK(destination(host, "a").rotation == 0);
    CHECK_FALSE(host.set_destination_rotation(QStringLiteral("a"), 90));
    // Nor can it be given either.
    CHECK_FALSE(host.set_destination_format(QStringLiteral("a"), 0, true));
    CHECK_FALSE(host.last_error().isEmpty());
    CHECK_FALSE(host.set_destination_audio(QStringLiteral("a"), false));
    CHECK_FALSE(destination(host, "a").video);
    CHECK(destination(host, "a").audio);
}

TEST_CASE("An audience window draws no taller than its limit, filling its screen",
          "[render][window][destinations]")
{
    OutputWindowHost host;
    const QString dest = seventhslide::test::open_on_first_display(host, QStringLiteral("out-main"));
    host.present(QStringLiteral("out-main"), canvas(1920, 1080));
    const QPointer<seventhslide::render::OutputWindow> win = host.window(QStringLiteral("out-main"));
    REQUIRE(win != nullptr);
    const QSize full = win->snapshot().size();
    REQUIRE(full.height() >= 4);

    // The same window, drawing smaller in the screen's shape.
    const int half = full.height() / 2;
    REQUIRE(host.set_destination_format(dest, half, true));
    REQUIRE(win != nullptr);
    CHECK(host.window(QStringLiteral("out-main")) == win.data());
    CHECK(win->snapshot().size() == destination_send_size(full, half));

    // Kept when it opens again.
    REQUIRE(host.set_destination_enabled(dest, false));
    REQUIRE(host.set_destination_enabled(dest, true));
    host.present(QStringLiteral("out-main"), canvas(1920, 1080));
    REQUIRE(host.window(QStringLiteral("out-main")) != nullptr);
    CHECK(host.window(QStringLiteral("out-main"))->snapshot().size()
          == destination_send_size(full, half));

    REQUIRE(host.set_destination_format(dest, 0, true));
    CHECK(host.window(QStringLiteral("out-main"))->snapshot().size() == full);
}

TEST_CASE("A live NDI destination changes its format without going down",
          "[render][ndi][destinations]")
{
    if (!seventhslide::render::ndi_runtime_available()) {
        SKIP("no NDI runtime installed");
    }
    OutputWindowHost host;
    const QString ndi = host.add_destination(QStringLiteral("out-main"), QStringLiteral("ndi"));
    REQUIRE_FALSE(ndi.isEmpty());
    REQUIRE(host.set_destination_source_name(ndi, QStringLiteral("SeventhSlide HostFormatTest")));
    REQUIRE(host.set_destination_enabled(ndi, true));
    const auto live = [&] {
        const auto* d = host.registry().find(ndi);
        REQUIRE(d != nullptr);
        return host.is_live(*d);
    };
    REQUIRE(live());
    REQUIRE(host.set_destination_format(ndi, 360, true));
    CHECK(live());
    REQUIRE(host.set_destination_format(ndi, 360, false));
    CHECK(live());
    REQUIRE(host.set_destination_format(ndi, 0, true));
    CHECK(live());
}
