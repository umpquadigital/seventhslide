#include <catch2/catch_test_macros.hpp>

#include "ndi_test_receiver.hpp"
#include "scene_frame_helpers.hpp"
#include "test_wait.hpp"

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/library/audio_mix_store.hpp>

#include <seventhslide/render/ndi_output.hpp>
#include <seventhslide/render/ndi_runtime.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QSize>
#include <QString>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <numbers>
#include <thread>
#include <vector>

using seventhslide::render::NdiSink;
using seventhslide::render::ndi_default_source_name;
using seventhslide::render::ndi_runtime_available;
using seventhslide::render::ndi_sanitize_source_name;
using seventhslide::test::NdiTestReceiver;
using seventhslide::test::ToneEngine;
using seventhslide::test::own_source_name;
using seventhslide::test::peak;
using seventhslide::test::run_events_for;
using seventhslide::test::wait_until;
namespace audio = seventhslide::audio;

namespace {

/// Skip the test on a machine without an NDI runtime.
void require_ndi_runtime()
{
    if (!ndi_runtime_available()) {
        SKIP("no NDI runtime installed");
    }
}

/// What a receiver hears of a mixer that runs in bursts.
struct BurstTake {
    bool connected = false;
    /// The latest a burst started, not counting time the one before it took.
    std::chrono::steady_clock::duration lateness{};
    /// Two seconds, from half a second after the first burst.
    NdiTestReceiver::Audio heard;
};

BurstTake hear_bursts()
{
    BurstTake take;
    ToneEngine tone;
    auto& engine = tone.engine;

    NdiSink sink;
    sink.set_audio(&engine.mixer(), "out", true);
    const QString name = own_source_name(QStringLiteral("BurstTest"));
    REQUIRE(sink.start(name, QSize(320, 180)));
    REQUIRE(sink.sending_audio());

    NdiTestReceiver receiver;
    REQUIRE(receiver.ready());
    take.connected = receiver.connect(name.toStdString(), std::chrono::seconds(10));
    if (!take.connected) {
        return take;
    }
    // Silence so far: once it is heard, the receiver is connected.
    (void)receiver.capture(audio::k_block_frames, std::chrono::seconds(10));

    // The mixer as a busy Listen device drives it: four blocks at once every
    // 40 ms, never one every 10 ms. Twice that to begin with, as a device
    // fills its buffer: with less, NdiSink's own buffer comes within a
    // hair of running dry before each burst, until it has settled.
    std::atomic<bool> done{false};
    std::thread clock([&] {
        std::vector<float> listen(audio::k_block_frames * audio::k_channels);
        auto due = std::chrono::steady_clock::now();
        auto last_ended = due;
        for (int blocks = 8;; blocks = 4) {
            take.lateness = std::max(take.lateness,
                                     std::chrono::steady_clock::now() - std::max(due, last_ended));
            for (int i = 0; i < blocks; ++i) {
                engine.render(listen.data(), audio::k_block_frames);
            }
            if (done) {
                return;
            }
            last_ended = std::chrono::steady_clock::now();
            due += std::chrono::milliseconds(40);
            std::this_thread::sleep_until(due);
        }
    });
    (void)receiver.capture(24000, std::chrono::seconds(10));
    take.heard = receiver.capture(96000, std::chrono::seconds(10));
    done = true;
    clock.join();
    return take;
}

}  // namespace

TEST_CASE("NDI source names are sanitized for mDNS", "[render][ndi]")
{
    REQUIRE(ndi_sanitize_source_name(QStringLiteral("  Main  "))
            == QStringLiteral("Main"));
    // Parentheses and commas are how the runtime and receivers split
    // machine/source names; strip them rather than emit an ambiguous name.
    REQUIRE(ndi_sanitize_source_name(QStringLiteral("Main (Left), rear"))
            == QStringLiteral("Main Left rear"));
    REQUIRE(ndi_sanitize_source_name(QStringLiteral("a\tb\nc")) == QStringLiteral("a b c"));
    REQUIRE(ndi_sanitize_source_name(QStringLiteral("   ")).isEmpty());
    REQUIRE(ndi_sanitize_source_name(QString()).isEmpty());
    // Non-ASCII names are legal and must survive.
    REQUIRE(ndi_sanitize_source_name(QStringLiteral("Café")) == QStringLiteral("Café"));
}

TEST_CASE("NDI default source name is derived from the output", "[render][ndi]")
{
    REQUIRE(ndi_default_source_name(QStringLiteral("Main"))
            == QStringLiteral("SeventhSlide Main"));
    REQUIRE(ndi_default_source_name(QString()) == QStringLiteral("SeventhSlide"));
    REQUIRE(ndi_default_source_name(QStringLiteral("  ")) == QStringLiteral("SeventhSlide"));
}

TEST_CASE("NdiSink refuses to start without a source name", "[render][ndi]")
{
    NdiSink sink;
    REQUIRE_FALSE(sink.start(QString(), QSize(640, 360)));
    REQUIRE_FALSE(sink.is_live());
    REQUIRE(sink.last_error().contains(QStringLiteral("needs a source name")));
    REQUIRE(sink.status().receivers == -1);
}

TEST_CASE("NdiSink reports the missing runtime instead of crashing", "[render][ndi]")
{
    if (ndi_runtime_available()) {
        SKIP("an NDI runtime is installed on this machine");
    }
    NdiSink sink;
    REQUIRE_FALSE(sink.start(QStringLiteral("SeventhSlide Test"), QSize(640, 360)));
    REQUIRE_FALSE(sink.is_live());
    REQUIRE(sink.last_error().contains(QStringLiteral("NDI")));
}

TEST_CASE("NdiSink streams to a real runtime", "[render][ndi][live]")
{
    require_ndi_runtime();

    NdiSink sink;
    REQUIRE(sink.start(QStringLiteral("SeventhSlide SelfTest"), QSize(640, 360)));
    REQUIRE(sink.is_live());
    REQUIRE(sink.target() == QStringLiteral("SeventhSlide SelfTest"));
    REQUIRE(sink.output_size() == QSize(640, 360));
    // No frame presented yet: the base fills with the letterbox color and the
    // sink still streams, so receivers see black rather than nothing.
    REQUIRE(sink.status().receivers >= 0);

    // Let the keepalive timer run: this exercises deliver() on unchanged
    // frames.
    run_events_for(250);
    REQUIRE(sink.is_live());
    REQUIRE(sink.status().receivers >= 0);

    SECTION("a presented frame resizes the stream")
    {
        seventhslide::scene::SceneFrame frame{.canvas_width = 1280, .canvas_height = 720};
        sink.present(seventhslide::scene::share_frame(frame));
        REQUIRE(sink.output_size() == QSize(1280, 720));
        run_events_for(100);
        REQUIRE(sink.is_live());
    }

    SECTION("alpha can be toggled on a live sender")
    {
        // A picture with nothing see-through is a solid key only with alpha on.
        sink.present(seventhslide::scene::share_frame(seventhslide::test::plain_frame(
            seventhslide::scene::SceneMode::Song, 640, 360, "#336699")));
        run_events_for(100);
        REQUIRE_FALSE(sink.solid_key());
        sink.set_alpha_enabled(true);
        REQUIRE(wait_until([&] { return sink.solid_key(); }));
        run_events_for(100);
        REQUIRE(sink.is_live());
        sink.set_alpha_enabled(false);
        REQUIRE(wait_until([&] { return !sink.solid_key(); }));
        REQUIRE(sink.is_live());
    }

    sink.stop();
    REQUIRE_FALSE(sink.is_live());
    REQUIRE(sink.status().receivers == -1);

    // Restarting the same sink must work (destination re-enable).
    REQUIRE(sink.start(QStringLiteral("SeventhSlide SelfTest"), QSize(320, 180)));
    REQUIRE(sink.is_live());
}

TEST_CASE("NdiSink sends its output's mix as NDI audio", "[render][ndi][live][audio]")
{
    require_ndi_runtime();
    // The mixer on its own timer.
    ToneEngine tone;
    auto& engine = tone.engine;
    engine.start_timer();

    NdiSink sink;
    sink.set_audio(&engine.mixer(), "out", true);
    REQUIRE_FALSE(sink.sending_audio());  // not live yet
    const QString name = own_source_name(QStringLiteral("AudioTest"));
    REQUIRE(sink.start(name, QSize(320, 180)));
    REQUIRE(sink.sending_audio());

    NdiTestReceiver receiver;
    REQUIRE(receiver.ready());
    if (!receiver.connect(name.toStdString(), std::chrono::seconds(10))) {
        SKIP("this machine does not see its own NDI sources (mDNS)");
    }
    // A receiver's first frames can be from before it settled: take a second
    // and judge the last half.
    auto heard = receiver.capture(48000, std::chrono::seconds(10));
    REQUIRE(heard.sample_rate == 48000);
    REQUIRE(heard.channels == 2);
    REQUIRE(heard.fourcc == seventhslide::render::ndi::k_fourcc_fltp);
    REQUIRE(heard.interleaved.size() >= 48000 * 2);
    const std::vector<float> settled(heard.interleaved.end() - 24000 * 2, heard.interleaved.end());
    // Left and right arrive as sent, each on its own side.
    CHECK(std::abs(peak(settled, 0) - 0.5f) < 0.02f);
    CHECK(std::abs(peak(settled, 1) - 0.25f) < 0.02f);

    // The output's fader acts on what is sent: -6 dB is half.
    engine.mixer().set_strip(audio::StripKind::Output, "out",
                             seventhslide::library::ChannelMix{-6.0206, false, false});
    (void)receiver.capture(24000, std::chrono::seconds(5));
    heard = receiver.capture(24000, std::chrono::seconds(5));
    CHECK(std::abs(peak(heard.interleaved, 0) - 0.25f) < 0.02f);

    // Send audio off: the pictures carry on, the sound stops.
    sink.set_audio(&engine.mixer(), "out", false);
    CHECK_FALSE(sink.sending_audio());
    CHECK(sink.is_live());
    sink.set_audio(&engine.mixer(), "out", true);
    CHECK(sink.sending_audio());

    // Stopped, it has left the mixer: the clock runs on without it.
    sink.stop();
    CHECK_FALSE(sink.sending_audio());
    run_events_for(50);
}

TEST_CASE("NdiSink sends its sound evenly when the mixer runs in bursts",
          "[render][ndi][live][audio]")
{
    require_ndi_runtime();
    // For some four seconds after the double first burst, the sink's buffer
    // rides out bursts up to 20 ms late. A Mac makes them about 10 ms late,
    // saving power, but a busy machine can hold one up for longer: that take
    // is not judged.
    BurstTake take;
    int takes = 0;
    do {
        if (++takes > 5) {
            SKIP("this machine is too busy: it ran the mixer "
                 << std::chrono::duration_cast<std::chrono::milliseconds>(take.lateness).count()
                 << " ms late");
        }
        take = hear_bursts();
        if (!take.connected) {
            SKIP("this machine does not see its own NDI sources (mDNS)");
        }
    } while (take.lateness > std::chrono::milliseconds(15));

    const auto& heard = take.heard;
    REQUIRE(heard.interleaved.size() >= 96000 * 2);
    // Block by block, each frame timed to follow the last exactly, as a
    // receiver plays it.
    CHECK(std::ranges::all_of(heard.frame_samples, [](int n) {
        return n == static_cast<int>(audio::k_block_frames);
    }));
    int jumps = 0;
    for (std::size_t i = 1; i < heard.timecodes.size(); ++i) {
        const std::int64_t length =
            std::int64_t{heard.frame_samples[i - 1]} * 10'000'000 / audio::k_sample_rate;
        jumps += heard.timecodes[i] - heard.timecodes[i - 1] != length ? 1 : 0;
    }
    CHECK(jumps == 0);
    // And the tone unbroken: no step larger than it makes between samples, at
    // half scale.
    const float max_step = 0.5f * 2.0f * std::numbers::pi_v<float>
                           * static_cast<float>(seventhslide::test::k_tone_hz) / 48000.0f * 1.1f;
    int clicks = 0;
    for (std::size_t i = 2; i < heard.interleaved.size(); i += 2) {
        clicks += std::abs(heard.interleaved[i] - heard.interleaved[i - 2]) > max_step ? 1 : 0;
    }
    CHECK(clicks == 0);
}

TEST_CASE("NdiSink sends its picture no taller than its limit, or its sound alone",
          "[render][ndi][live][audio]")
{
    require_ndi_runtime();
    ToneEngine tone;
    auto& engine = tone.engine;
    engine.start_timer();

    NdiSink sink;
    sink.set_audio(&engine.mixer(), "out", true);
    sink.set_max_height(360);
    const QString name = own_source_name(QStringLiteral("FormatTest"));
    REQUIRE(sink.start(name, QSize(1280, 720)));
    CHECK(sink.output_size() == QSize(640, 360));

    NdiTestReceiver receiver;
    REQUIRE(receiver.ready());
    if (!receiver.connect(name.toStdString(), std::chrono::seconds(10), true)) {
        SKIP("this machine does not see its own NDI sources (mDNS)");
    }
    // What arrives after a change has settled: what was in flight goes first.
    const auto settled = [&] {
        (void)receiver.watch(std::chrono::milliseconds(500));
        return receiver.watch(std::chrono::milliseconds(1500));
    };

    // Its picture at its limit, its sound beside it.
    auto seen = settled();
    CHECK(seen.video_frames > 0);
    CHECK(seen.width == 640);
    CHECK(seen.height == 360);
    CHECK(seen.frame_rate == 30);
    CHECK(seen.audio_frames > 0);

    // The limit lifted, the same sender sends the canvas's size.
    sink.set_max_height(0);
    seen = settled();
    CHECK(seen.width == 1280);
    CHECK(seen.height == 720);

    // Receivers are told another frame rate as it is given.
    sink.set_frame_rate(60);
    seen = settled();
    CHECK(seen.video_frames > 0);
    CHECK(seen.frame_rate == 60);
    sink.set_frame_rate(29.97);
    seen = settled();
    CHECK(seen.frame_rate == 30000.0 / 1001.0);

    // Sound alone: no pictures, the sound carries on, and the receiver is
    // still counted.
    sink.set_video_enabled(false);
    seen = settled();
    CHECK(seen.video_frames == 0);
    CHECK(seen.audio_frames > 0);
    CHECK(sink.status().receivers >= 1);

    // And the pictures back.
    sink.set_video_enabled(true);
    seen = settled();
    CHECK(seen.video_frames > 0);
    CHECK(sink.is_live());

    sink.stop();
    run_events_for(50);
}
