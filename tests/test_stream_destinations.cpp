// SRT, RTMP and recording destinations: what a new one is, how its stream
// settings are checked and kept, and a live one whose row follows its stream
// (waiting, sending).

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include "destination_rows.hpp"
#include "lan_addresses.hpp"
#include "output_host_test_helpers.hpp"
#include "row_values.hpp"
#include "stream_test_receiver.hpp"
#include "test_wait.hpp"

#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/render/stream_output.hpp>
#include <seventhslide/scene/scene_frame.hpp>
#include <seventhslide/stream/encoder_catalog.hpp>
#include <seventhslide/stream/stream_settings.hpp>
#include <seventhslide/stream/streamer.hpp>

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QStringList>
#include <QTemporaryDir>
#include <QUrl>
#include <QVariantMap>

#include <chrono>
#include <string>

using seventhslide::render::DestinationKind;
using seventhslide::render::OutputWindowHost;
using seventhslide::stream::SrtMode;
using seventhslide::stream::StreamSettings;
using seventhslide::test::added_destination;
using seventhslide::test::destination_record;
using namespace std::chrono_literals;

namespace {

using seventhslide::test::wait_until;

[[nodiscard]] QVariantMap row_of(const OutputWindowHost& host, const QString& id)
{
    INFO("row " << id.toStdString());
    const auto row = seventhslide::test::map_with(seventhslide::app::destination_rows(host), "id", id);
    REQUIRE_FALSE(row.isEmpty());
    return row;
}

}  // namespace

TEST_CASE("A new SRT destination waits for a receiver on a port of its own",
          "[render][srt][destinations]")
{
    if (!seventhslide::stream::srt_supported()) {
        SKIP("this FFmpeg cannot send SRT");
    }
    OutputWindowHost host;
    const QString a = added_destination(host, QStringLiteral("out-main"), QStringLiteral("srt"));
    const QString b = added_destination(host, QStringLiteral("out-main"), QStringLiteral("srt"));
    const auto* da = host.registry().find(a);
    const auto* db = host.registry().find(b);
    CHECK(da->stream.mode == SrtMode::Listener);
    CHECK(da->stream.port == seventhslide::stream::k_default_port);
    CHECK(db->stream.port == seventhslide::stream::k_default_port + 1);
    CHECK(da->target_key == QStringLiteral("srt://:9000"));
    CHECK(da->audio);

    // What the editor is shown: the settings, never the passphrase.
    const auto row = row_of(host, a);
    CHECK(row.value(QStringLiteral("type")).toString() == QStringLiteral("srt"));
    CHECK(row.value(QStringLiteral("sizable")).toBool());
    CHECK(row.value(QStringLiteral("audioCapable")).toBool());
    CHECK(row.value(QStringLiteral("streamState")).toString() == QStringLiteral("stopped"));
    const auto stream = row.value(QStringLiteral("stream")).toMap();
    CHECK(stream.value(QStringLiteral("mode")).toString() == QStringLiteral("listener"));
    CHECK(stream.value(QStringLiteral("port")).toInt() == 9000);
    CHECK(stream.value(QStringLiteral("preset")).toString() == QStringLiteral("low_delay"));
    CHECK_FALSE(stream.value(QStringLiteral("encrypted")).toBool());
    CHECK_FALSE(stream.contains(QStringLiteral("passphrase")));
}

TEST_CASE("An SRT destination's stream settings are checked and kept with it",
          "[render][srt][destinations]")
{
    OutputWindowHost host;
    host.replace_destinations(
        nlohmann::json::array({destination_record("s", "srt"), destination_record("n", "ndi")}));
    // A record with no stream settings streams as a new one does.
    REQUIRE(host.registry().find(QStringLiteral("s"))->stream == StreamSettings{});

    // The editor's changes, a few at a time, over what it has.
    const auto changed = [&](const QVariantMap& changes) {
        return seventhslide::app::stream_settings_from(
            changes, host.registry().find(QStringLiteral("s"))->stream);
    };
    // Sending to a receiver, saved before its address is: switched on, it
    // says what it still needs.
    auto caller = changed({{QStringLiteral("mode"), QStringLiteral("caller")}});
    REQUIRE(caller);
    REQUIRE(host.set_destination_stream(QStringLiteral("s"), *caller));
    CHECK(host.registry().find(QStringLiteral("s"))->stream.mode == SrtMode::Caller);
    if (seventhslide::stream::srt_supported()) {
        CHECK_FALSE(host.set_destination_enabled(QStringLiteral("s"), true));
        CHECK(host.last_error().contains(QStringLiteral("address")));
    }
    // A wrong port is refused, and changes nothing.
    auto bad = changed({{QStringLiteral("port"), 70000}});
    REQUIRE(bad);
    CHECK_FALSE(host.set_destination_stream(QStringLiteral("s"), *bad));
    CHECK_FALSE(host.last_error().isEmpty());
    CHECK(host.registry().find(QStringLiteral("s"))->stream.port == 9000);
    caller = changed({{QStringLiteral("mode"), QStringLiteral("caller")},
                      {QStringLiteral("host"), QStringLiteral(" studio.local ")},
                      {QStringLiteral("port"), QStringLiteral("9100")},
                      {QStringLiteral("preset"), QStringLiteral("reliable")},
                      {QStringLiteral("codec"), QStringLiteral("h264")},
                      {QStringLiteral("bitrateKbps"), 8000},
                      {QStringLiteral("passphrase"), QStringLiteral("correct horse battery")}});
    REQUIRE(caller);
    REQUIRE(host.set_destination_stream(QStringLiteral("s"), *caller));
    const auto* d = host.registry().find(QStringLiteral("s"));
    CHECK(d->stream.host == "studio.local");
    CHECK(d->stream.port == 9100);
    CHECK(d->target_key == QStringLiteral("srt://studio.local:9100"));
    CHECK(row_of(host, QStringLiteral("s")).value(QStringLiteral("stream")).toMap()
              .value(QStringLiteral("encrypted")).toBool());

    // Waiting for a receiver again: on every address, with the receiver's
    // kept for switching back.
    const auto listener = changed({{QStringLiteral("mode"), QStringLiteral("listener")}});
    REQUIRE(listener);
    REQUIRE(host.set_destination_stream(QStringLiteral("s"), *listener));
    CHECK(d->target_key == QStringLiteral("srt://:9100"));
    CHECK(d->stream.host == "studio.local");
    REQUIRE(host.set_destination_stream(QStringLiteral("s"), *caller));
    CHECK(d->target_key == QStringLiteral("srt://studio.local:9100"));

    // Names it does not know, and kinds that do not stream.
    CHECK_FALSE(changed({{QStringLiteral("mode"), QStringLiteral("rendezvous")}}));
    CHECK_FALSE(changed({{QStringLiteral("codec"), QStringLiteral("av1")}}));
    CHECK_FALSE(host.set_destination_stream(QStringLiteral("n"), StreamSettings{}));
    CHECK_FALSE(changed({{QStringLiteral("port"), QStringLiteral("x")}}).value().port > 0);

    // Kept with the destination for the next launch, passphrase and all.
    OutputWindowHost reloaded;
    reloaded.replace_destinations(host.destination_records());
    CHECK(reloaded.registry().find(QStringLiteral("s"))->stream == d->stream);
}

TEST_CASE("An RTMP destination has its server and key, and shows only the server",
          "[render][rtmp][destinations]")
{
    namespace stream = seventhslide::stream;
    if (!stream::rtmp_supported()) {
        SKIP("this FFmpeg cannot send RTMP");
    }
    OutputWindowHost host;
    const QString id = added_destination(host, QStringLiteral("out-main"), QStringLiteral("rtmp"));
    const auto* d = host.registry().find(id);
    CHECK(d->stream == stream::new_stream(stream::StreamKind::Rtmp));
    CHECK(d->target_key.isEmpty());
    CHECK(d->audio);
    CHECK(row_of(host, id).value(QStringLiteral("sizable")).toBool());
    CHECK(row_of(host, id).value(QStringLiteral("audioCapable")).toBool());

    // Given one at a time; it goes on only with both. Pasted with a space.
    const auto change = [&](const QString& of, const char* what, const QString& to) {
        const auto changed = seventhslide::app::stream_settings_from(
            {{QLatin1String(what), to}}, host.registry().find(of)->stream);
        return host.set_destination_stream(of, *changed);
    };
    CHECK_FALSE(host.set_destination_enabled(id, true));
    CHECK(host.last_error() == QStringLiteral("Enter the server to stream to."));
    CHECK_FALSE(change(id, "server", QStringLiteral("live.example.com")));
    REQUIRE(change(id, "server", QStringLiteral(" rtmps://live.example.com/app ")));
    CHECK_FALSE(host.set_destination_enabled(id, true));
    CHECK(host.last_error() == QStringLiteral("Enter the stream key."));
    REQUIRE(change(id, "streamKey", QStringLiteral("secret-key\n")));
    CHECK(d->stream.stream_key == "secret-key");
    CHECK(d->target_key == QStringLiteral("rtmps://live.example.com"));

    const auto row = row_of(host, id);
    const auto shown = row.value(QStringLiteral("stream")).toMap();
    CHECK(shown.value(QStringLiteral("server")).toString() == QStringLiteral("rtmps://live.example.com/app"));
    CHECK(shown.value(QStringLiteral("hasKey")).toBool());
    CHECK_FALSE(QJsonDocument::fromVariant(row).toJson().contains("secret-key"));

    // Not another kind's settings.
    CHECK_FALSE(host.set_destination_stream(id, StreamSettings{}));
}

TEST_CASE("Two RTMP destinations stream to one server at once", "[render][rtmp][destinations]")
{
    OutputWindowHost host;
    const nlohmann::json stream{{"stream", {{"server", "rtmp://127.0.0.1:1/live"}, {"stream_key", "a"}}}};
    host.replace_destinations(nlohmann::json::array(
        {destination_record("a", "rtmp", stream), destination_record("b", "rtmp", stream)}));
    const auto& registry = host.registry();
    CHECK(registry.others_on_target(DestinationKind::Rtmp, QStringLiteral("rtmp://127.0.0.1:1"),
                                    QStringLiteral("a"))
              .isEmpty());
}

TEST_CASE("An RTMP destination's copy has its server, and needs a key of its own",
          "[render][rtmp][destinations]")
{
    OutputWindowHost host;
    host.replace_destinations(nlohmann::json::array({destination_record(
        "a", "rtmp",
        {{"stream", {{"server", "rtmps://live.example.com/app"}, {"stream_key", "secret-key"},
                     {"bitrate_kbps", 6000}}}})}));
    const auto* copy = host.registry().find(host.duplicate_destination(QStringLiteral("a")));
    REQUIRE(copy != nullptr);
    auto expected = host.registry().find(QStringLiteral("a"))->stream;
    REQUIRE(expected.stream_key == "secret-key");
    expected.stream_key.clear();
    CHECK(copy->stream == expected);
    CHECK(copy->target_key == QStringLiteral("rtmps://live.example.com"));
}

TEST_CASE("A recording destination's copy records to the same folder and name",
          "[render][record][destinations]")
{
    OutputWindowHost host;
    host.replace_destinations(nlohmann::json::array({destination_record(
        "a", "record",
        {{"stream", {{"folder", "/videos"}, {"file_name", "Sunday"}, {"format", "mkv"}}}})}));
    const auto* copy = host.registry().find(host.duplicate_destination(QStringLiteral("a")));
    REQUIRE(copy != nullptr);
    // Its files are numbered past the other's.
    CHECK(copy->stream == host.registry().find(QStringLiteral("a"))->stream);
    CHECK(copy->stream.file_name == "Sunday");
    CHECK(copy->target_key == QStringLiteral("Sunday"));
}

TEST_CASE("A recording destination records while its output is live", "[render][record][live]")
{
    namespace stream = seventhslide::stream;
    if (stream::usable_encoders(stream::VideoCodec::H264).empty()) {
        SKIP("no H.264 encoder opens here");
    }
    const QTemporaryDir folder;
    OutputWindowHost host;
    const QString id = added_destination(host, QStringLiteral("out-main"), QStringLiteral("record"));
    const auto* d = host.registry().find(id);
    // A new one records to a folder that is there.
    CHECK(QDir(QString::fromStdString(d->stream.folder)).exists());
    CHECK(d->audio);

    // The folder dialog gives a URL.
    const auto chosen = seventhslide::app::stream_settings_from(
        {{QStringLiteral("folder"), QUrl::fromLocalFile(folder.path()).toString()},
         {QStringLiteral("fileName"), QStringLiteral("Sunday ")},
         {QStringLiteral("format"), QStringLiteral("mkv")}},
        d->stream);
    REQUIRE(chosen);
    CHECK_FALSE(seventhslide::app::stream_settings_from(
        {{QStringLiteral("format"), QStringLiteral("avi")}}, d->stream));
    REQUIRE(host.set_destination_stream(id, *chosen));
    const auto shown = row_of(host, id).value(QStringLiteral("stream")).toMap();
    CHECK(shown.value(QStringLiteral("folder")).toString() == QDir::toNativeSeparators(folder.path()));
    CHECK(shown.value(QStringLiteral("fileName")).toString() == QStringLiteral("Sunday"));
    CHECK(shown.value(QStringLiteral("format")).toString() == QStringLiteral("mkv"));

    seventhslide::scene::SceneFrame white{
        .output_id = "out-main", .canvas_width = 640, .canvas_height = 360};
    white.background.type = seventhslide::layout::BackgroundType::Color;
    white.background.color = "#ffffff";
    host.present(QStringLiteral("out-main"), seventhslide::scene::share_frame(white));

    // One file for each time it goes live.
    const auto recorded = [&] {
        return wait_until([&] {
            return row_of(host, id).value(QStringLiteral("streamState")).toString()
                   == QStringLiteral("sending");
        }, 10000)
                   ? row_of(host, id).value(QStringLiteral("streamFile")).toString()
                   : QString();
    };
    REQUIRE(host.set_destination_enabled(id, true));
    CHECK(recorded() == QStringLiteral("Sunday.mkv"));
    const QString first = folder.filePath(QStringLiteral("Sunday.mkv"));
    REQUIRE(wait_until([&] { return QFileInfo(first).size() > 0; }, 10000));
    host.set_live(false);
    host.set_live(true);
    host.restore();
    CHECK(recorded() == QStringLiteral("Sunday 2.mkv"));
    REQUIRE(host.set_destination_enabled(id, false));
    REQUIRE(stream::Streamer::finish_stopped(10s));

    // It opens on the output's picture.
    seventhslide::test::StreamTestReceiver player;
    REQUIRE(player.open("file:" + first.toStdString(), {}, 15s));
    CHECK(player.first_picture_luma(5s).value_or(0) > 200);
}

TEST_CASE("The certificates the system trusts are there for FFmpeg to read", "[render][rtmp]")
{
    const auto trusted = QSslConfiguration::systemCaCertificates();
    if (trusted.isEmpty()) {
        SKIP("this system has none, or Qt cannot read them");
    }
    const auto file = QString::fromStdString(seventhslide::render::system_certificates_file());
    CHECK(QSslCertificate::fromPath(file).size() == trusted.size());
}

TEST_CASE("A live SRT destination's row follows its stream", "[render][srt][live]")
{
    namespace stream = seventhslide::stream;
    if (!stream::srt_supported()
        || (stream::usable_encoders(stream::VideoCodec::H264).empty()
            && stream::usable_encoders(stream::VideoCodec::H265).empty())) {
        SKIP("this FFmpeg cannot send SRT, or no H.264/H.265 encoder opens here");
    }
    OutputWindowHost host;
    const QString id = added_destination(host, QStringLiteral("out-main"), QStringLiteral("srt"));
    StreamSettings s = host.registry().find(id)->stream;
    s.port = seventhslide::test::free_udp_port();
    REQUIRE(s.port > 0);
    if (!stream::usable_encoders(stream::VideoCodec::H264).empty()) {
        s.codec = stream::VideoCodec::H264;
    }
    REQUIRE(host.set_destination_stream(id, s));

    QSignalSpy told(&host, &OutputWindowHost::sinkStatusChanged);
    REQUIRE(host.set_destination_enabled(id, true));
    REQUIRE(host.is_live(*host.registry().find(id)));
    const auto state = [&] {
        return row_of(host, id).value(QStringLiteral("streamState")).toString();
    };
    // Said as it happens, not found on the next reload.
    REQUIRE(wait_until([&] { return told.count() > 0 && state() == QStringLiteral("waiting"); }));
    // Where a receiver finds it, on each of this computer's addresses.
    QStringList reach;
    for (const QString& address : seventhslide::app::lan_addresses()) {
        reach << QStringLiteral("srt://%1:%2").arg(address).arg(s.port);
    }
    const auto waiting = row_of(host, id).value(QStringLiteral("stream")).toMap();
    CHECK(waiting.value(QStringLiteral("reachAt")).toStringList() == reach);

    seventhslide::test::StreamTestReceiver receiver;
    REQUIRE(receiver.open("srt://127.0.0.1:" + std::to_string(s.port), {{"mode", "caller"}}, 15s));
    REQUIRE(wait_until([&] { return state() == QStringLiteral("sending"); }, 5000));
    CHECK_FALSE(host.sink_status(id).encoder.isEmpty());
    CHECK(row_of(host, id).value(QStringLiteral("bitrateKbps")).toInt() > 0);

    // Another canvas or frame rate starts the stream again, at that.
    seventhslide::scene::SceneFrame white{
        .output_id = "out-main", .canvas_width = 640, .canvas_height = 360};
    white.background.type = seventhslide::layout::BackgroundType::Color;
    white.background.color = "#ffffff";
    host.present(QStringLiteral("out-main"), seventhslide::scene::share_frame(white));
    REQUIRE(host.set_destination_frame_rate(id, 60));
    seventhslide::test::StreamTestReceiver again;
    REQUIRE(again.open("srt://127.0.0.1:" + std::to_string(s.port), {{"mode", "caller"}}, 15s));
    CHECK(again.info().frame_rate == 60);
    CHECK(again.info().width == 640);
    CHECK(again.info().height == 360);
    // And the output's picture is on it.
    CHECK(wait_until([&] { return again.first_picture_luma(5s).value_or(0) > 200; }));

    // A part of the output is sent at the part's size.
    using seventhslide::render::PartShown;
    REQUIRE(host.set_destination_part(id, {.shown = PartShown::Grid, .grid = {.columns = 2, .rows = 1}}));
    seventhslide::test::StreamTestReceiver half;
    REQUIRE(half.open("srt://127.0.0.1:" + std::to_string(s.port), {{"mode", "caller"}}, 15s));
    CHECK(half.info().width == 320);
    CHECK(half.info().height == 360);

    // Another SRT destination waiting on the same port takes it.
    const QString other = added_destination(host, QStringLiteral("out-main"), QStringLiteral("srt"));
    REQUIRE(host.set_destination_stream(other, s));
    REQUIRE(host.set_destination_enabled(other, true));
    CHECK_FALSE(host.registry().find(id)->enabled);
}
