// Receiving NDI, from this machine's own NDI output: the finder lists it, a
// receiver takes its pictures and its sound. Skipped without an NDI runtime,
// or where this machine does not see its own sources (mDNS).

#include <catch2/catch_test_macros.hpp>

#include "ndi_test_receiver.hpp"
#include "scene_frame_helpers.hpp"
#include "test_wait.hpp"

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/audio/stream_source.hpp>
#include <seventhslide/render/ndi_output.hpp>
#include <seventhslide/render/ndi_receive.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <atomic>
#include <cmath>
#include <string>
#include <vector>

using seventhslide::render::NdiFinder;
using seventhslide::render::NdiReceiver;
using seventhslide::render::NdiSink;
using seventhslide::test::own_source_name;
using seventhslide::test::peak;
using seventhslide::test::wait_until;

TEST_CASE("NDI from this machine is found and received, picture and sound",
          "[render][ndi][live][receive]")
{
    namespace audio = seventhslide::audio;
    if (!seventhslide::render::ndi_receive_available()) {
        SKIP("no NDI runtime that receives");
    }
    // Our own output, sending a red frame and a tone.
    seventhslide::test::ToneEngine tone;
    auto& engine = tone.engine;
    engine.start_timer();
    NdiSink sink;
    sink.set_audio(&engine.mixer(), "out", true);
    const QString sent_as = own_source_name(QStringLiteral("ReceiveTest"));
    REQUIRE(sink.start(sent_as, QSize(320, 180)));
    sink.present(seventhslide::scene::share_frame(seventhslide::test::plain_frame(
        seventhslide::scene::SceneMode::Song, 320, 180, "#ff0000")));

    // Found by name.
    NdiFinder finder;
    REQUIRE(finder.available());
    std::string name;
    const bool found = wait_until(
        [&] {
            for (const auto& s : finder.sources()) {
                if (s.find(sent_as.toStdString()) != std::string::npos) {
                    name = s;
                }
            }
            return !name.empty();
        },
        10000);
    if (!found) {
        SKIP("this machine does not see its own NDI sources (mDNS)");
    }

    // Received: its picture, at its size, and told when each arrives.
    std::atomic<int> told{0};
    audio::StreamSource sound;
    NdiReceiver receiver(name, [&] { ++told; }, sound);
    REQUIRE(receiver.available());
    // NDI compresses (4:2:2): red arrives as nearly red.
    const auto reddish = [](const QColor& c) { return c.red() > 230 && c.green() < 30 && c.blue() < 30; };
    REQUIRE(wait_until([&] { return !receiver.frame().isNull()
                                    && reddish(receiver.frame().pixelColor(160, 90)); }));
    CHECK(receiver.frame().size() == QSize(320, 180));
    CHECK(told > 0);
    CHECK(receiver.frame_rate() > 0.0);

    // NDI's preview stream: smaller, at the source's frame rate.
    {
        audio::StreamSource preview_sound;
        NdiReceiver preview(name, {}, preview_sound, NdiReceiver::Bandwidth::Preview);
        REQUIRE(wait_until([&] { return !preview.frame().isNull(); }, 10000));
        CHECK(preview.frame_rate() == receiver.frame_rate());
    }

    // And its sound, each side at its level.
    std::vector<float> block(audio::k_block_frames * audio::k_channels);
    REQUIRE(wait_until([&] {
        sound.read(block.data(), audio::k_block_frames);
        return peak(block, 0) > 0.45f;
    }));
    const float left = peak(block, 0);
    CHECK(left < 0.55f);
    CHECK(std::abs(peak(block, 1) - left / 2.0f) < 0.02f);
}

TEST_CASE("NDI receiving without a runtime that receives finds nothing", "[render][ndi]")
{
    if (seventhslide::render::ndi_receive_available()) {
        SKIP("this machine has an NDI runtime");
    }
    NdiFinder finder;
    CHECK_FALSE(finder.available());
    CHECK(finder.sources().empty());
    seventhslide::audio::StreamSource sound;
    NdiReceiver receiver("HOST (Camera)", {}, sound);
    CHECK_FALSE(receiver.available());
    CHECK(receiver.frame().isNull());
}
