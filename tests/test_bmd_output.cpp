#include <catch2/catch_test_macros.hpp>

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/render/bmd_output.hpp>
#include <seventhslide/render/bmd_runtime.hpp>

#include <QSize>
#include <QString>

#include <array>
#include <cstdint>
#include <limits>

using seventhslide::render::BmdDisplayModeInfo;
using seventhslide::render::BmdSink;
using seventhslide::render::bmd_audio_pack;
using seventhslide::render::bmd_audio_target_frames;
using seventhslide::render::bmd_audio_top_up;
using seventhslide::render::bmd_missing_message;
using seventhslide::render::bmd_no_device_message;
using seventhslide::render::bmd_runtime_available;

TEST_CASE("a Blackmagic sink with no device fails cleanly", "[render][bmd]")
{
    BmdSink sink;
    REQUIRE_FALSE(sink.is_live());
    sink.set_alpha_enabled(true);

    // Empty target: no device chosen at all.
    REQUIRE_FALSE(sink.start(QString(), QSize(1920, 1080)));
    REQUIRE_FALSE(sink.last_error().isEmpty());
    REQUIRE_FALSE(sink.is_live());

    // A device id that is not attached. Whichever of the two failures applies,
    // the operator gets the message that names their actual problem.
    REQUIRE_FALSE(sink.start(QStringLiteral("no-such-device"), QSize(1919, 1079)));
    REQUIRE_FALSE(sink.is_live());
    if (bmd_runtime_available()) {
        REQUIRE(sink.last_error() == bmd_no_device_message());
    } else {
        REQUIRE(sink.last_error() == bmd_missing_message());
    }

    // No card, so no mode and no keyer, and the canvas size made even.
    CHECK(sink.active_mode().key.isEmpty());
    CHECK_FALSE(sink.keying_active());
    CHECK(sink.output_size() == QSize(1918, 1078));
}

TEST_CASE("A Blackmagic card keeps two frames of sound, at least 40 ms", "[render][bmd][audio]")
{
    const auto mode = [](long long duration, long long scale) {
        return BmdDisplayModeInfo{.frame_duration = duration, .time_scale = scale};
    };
    // 1080p29.97: 1601.6 frames of sound to a picture.
    CHECK(bmd_audio_target_frames(mode(1001, 30000)) == 3204);
    // 1080i50 (25 frames): 1920 a picture.
    CHECK(bmd_audio_target_frames(mode(1000, 25000)) == 3840);
    // 1080p60: two pictures are only 33 ms, so the floor holds.
    CHECK(bmd_audio_target_frames(mode(1000, 60000)) == 1920);
    // A mode with no rate: the floor.
    CHECK(bmd_audio_target_frames(mode(0, 0)) == 1920);

    // Topped up to the target; nothing while it holds that much.
    CHECK(bmd_audio_top_up(0, 3204) == 3204);
    CHECK(bmd_audio_top_up(1200, 3204) == 2004);
    CHECK(bmd_audio_top_up(3204, 3204) == 0);
    CHECK(bmd_audio_top_up(5000, 3204) == 0);
}

TEST_CASE("A Blackmagic card's sound is 32-bit integers, clipped", "[render][bmd][audio]")
{
    const std::array<float, 6> in{0.0f, 1.0f, -1.0f, 0.5f, 1.7f, -3.0f};
    std::array<std::int32_t, 6> out{};
    bmd_audio_pack(in.data(), in.size(), out.data());
    constexpr auto top = std::numeric_limits<std::int32_t>::max();
    CHECK(out[0] == 0);
    CHECK(out[1] == top);
    CHECK(out[2] == -top);
    CHECK(out[3] == 1073741824);  // half scale, rounded
    CHECK(out[4] == top);          // clipped, not wrapped
    CHECK(out[5] == -top);
}

TEST_CASE("A Blackmagic sink joins the mixer only once a card takes its sound",
          "[render][bmd][audio]")
{
    seventhslide::audio::AudioEngine engine(seventhslide::audio::AudioEngine::Backend::Null);
    engine.mixer().set_routing({{"main"}, {{"out", {"main"}}}});

    BmdSink sink;
    sink.set_audio(&engine.mixer(), "out", true);
    // Not live: nothing to play it on.
    CHECK_FALSE(sink.sending_audio());
    REQUIRE_FALSE(sink.start(QStringLiteral("no-such-device"), QSize(1920, 1080)));
    CHECK_FALSE(sink.sending_audio());
    // Switched off and on again without a card: still nothing, and safe.
    sink.set_audio(&engine.mixer(), "out", false);
    sink.set_audio(nullptr, "out", true);
    CHECK_FALSE(sink.sending_audio());
    sink.stop();
}
