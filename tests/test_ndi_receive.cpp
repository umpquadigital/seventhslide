// Receiving NDI, from this machine's own NDI output: the finder lists it, a
// receiver takes its pictures and its sound. Skipped without an NDI runtime,
// or where this machine does not see its own sources (mDNS).

#include <catch2/catch_test_macros.hpp>

#include "ndi_test_receiver.hpp"
#include "test_qt_app.hpp"
#include "test_wait.hpp"

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/render/ndi_output.hpp>
#include <seventhslide/render/ndi_receive.hpp>
#include <seventhslide/render/ndi_runtime.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

using seventhslide::render::NdiFinder;
using seventhslide::render::NdiReceiver;
using seventhslide::render::NdiSink;

namespace {

using seventhslide::test::wait_until;

} // namespace

TEST_CASE("NDI from this machine is found and received, picture and sound",
          "[render][ndi][live][receive]")
{
    namespace audio = seventhslide::audio;
    seventhslide::test::ensure_qt_application();
    if (!seventhslide::render::ndi_receive_available()) {
        SKIP("no NDI runtime that receives");
    }
    // Our own output, sending a red frame and a tone.
    seventhslide::test::ToneEngine tone;
    auto& engine = tone.engine;
    engine.start_timer();
    NdiSink sink;
    sink.set_audio(&engine.mixer(), "out", true);
    REQUIRE(sink.start(QStringLiteral("SeventhSlide ReceiveTest"), QSize(320, 180)));
    seventhslide::scene::SceneFrame red;
    red.canvas_width = 320;
    red.canvas_height = 180;
    red.background.type = seventhslide::layout::BackgroundType::Color;
    red.background.color = "#ff0000";
    sink.present(seventhslide::scene::share_frame(red));

    // Found by name.
    NdiFinder finder;
    REQUIRE(finder.available());
    std::string name;
    const bool found = wait_until(
        [&] {
            for (const auto& s : finder.sources()) {
                if (s.find("SeventhSlide ReceiveTest") != std::string::npos) {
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
    NdiReceiver receiver(name, [&] { ++told; });
    REQUIRE(receiver.available());
    // NDI compresses (4:2:2): red arrives as nearly red.
    const auto reddish = [](const QColor& c) { return c.red() > 230 && c.green() < 30 && c.blue() < 30; };
    REQUIRE(wait_until([&] { return !receiver.frame().isNull()
                                    && reddish(receiver.frame().pixelColor(160, 90)); },
                       10000));
    CHECK(receiver.frame().size() == QSize(320, 180));
    CHECK(told > 0);
    const auto stats = receiver.stats();
    CHECK(stats.size == QSize(320, 180));
    CHECK(stats.frame_rate > 0.0);
    CHECK(stats.frames > 0);

    // NDI's preview stream: smaller, at the source's frame rate.
    {
        NdiReceiver preview(name, {}, NdiReceiver::Bandwidth::Preview);
        REQUIRE(wait_until([&] { return !preview.frame().isNull(); }, 10000));
        CHECK(preview.stats().frame_rate == stats.frame_rate);
    }

    // And its sound, each side at its level.
    std::vector<float> block(audio::k_block_frames * audio::k_channels);
    float left = 0.0f;
    float right = 0.0f;
    REQUIRE(wait_until(
        [&] {
            receiver.sound().read(block.data(), audio::k_block_frames);
            left = right = 0.0f;
            for (std::size_t i = 0; i < block.size(); i += 2) {
                left = std::max(left, std::abs(block[i]));
                right = std::max(right, std::abs(block[i + 1]));
            }
            return left > 0.45f;
        },
        10000));
    CHECK(left < 0.55f);
    CHECK(std::abs(right - left / 2.0f) < 0.02f);

    sink.stop();
}

TEST_CASE("NDI receiving without a runtime that receives finds nothing", "[render][ndi]")
{
    seventhslide::test::ensure_qt_application();
    if (seventhslide::render::ndi_receive_available()) {
        SKIP("this machine has an NDI runtime");
    }
    NdiFinder finder;
    CHECK_FALSE(finder.available());
    CHECK(finder.sources().empty());
    NdiReceiver receiver("HOST (Camera)", {});
    CHECK_FALSE(receiver.available());
    CHECK(receiver.frame().isNull());
}
