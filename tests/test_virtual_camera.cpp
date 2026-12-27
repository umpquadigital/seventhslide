#include <catch2/catch_test_macros.hpp>

#include "pixel_compare.hpp"

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/audio/pipewire_source.hpp>
#include <seventhslide/render/pixel_pack.hpp>
#include <seventhslide/render/virtual_camera.hpp>

#include <QImage>
#include <QSize>

using seventhslide::render::clamp_camera_size;
using seventhslide::render::encode_yuyv;
using seventhslide::render::is_virtual_camera_device;
using seventhslide::render::list_virtual_camera_devices;
using seventhslide::render::virtual_camera_implemented;

TEST_CASE("clamp_camera_size forces even 1080p-capped dimensions", "[render][vcam]")
{
    REQUIRE(clamp_camera_size(QSize(1920, 1080)) == QSize(1920, 1080));
    REQUIRE(clamp_camera_size(QSize(1919, 1079)) == QSize(1918, 1078));
    REQUIRE(clamp_camera_size(QSize(3840, 2160)) == QSize(1920, 1080));
    REQUIRE(clamp_camera_size(QSize(0, 0)) == QSize(1920, 1080));
    REQUIRE(clamp_camera_size(QSize(1, 1)) == QSize(2, 2));
}

TEST_CASE("encode_yuyv writes BT.601 limited YUYV", "[render][vcam]")
{
    REQUIRE(encode_yuyv(QImage()).isEmpty());

    // Y0 U Y1 V
    REQUIRE(encode_yuyv(seventhslide::test::solid_image({2, 1}, Qt::red))
            == QByteArray::fromHex("525a52f0"));
}

TEST_CASE("virtual camera listing ignores capture-only webcams", "[render][vcam]")
{
    const auto devices = list_virtual_camera_devices();
    for (const auto& d : devices) {
        REQUIRE(is_virtual_camera_device(d.path));
        REQUIRE(d.path.startsWith(QLatin1String("/dev/video")));
        REQUIRE_FALSE(d.label.isEmpty());
    }

    REQUIRE(virtual_camera_implemented() ==
#if defined(__linux__)
            true
#else
            false
#endif
    );
}

TEST_CASE("A virtual camera with no device offers no microphone", "[render][vcam][audio]")
{
    seventhslide::audio::Mixer mixer;
    mixer.set_routing({{"main"}, {{"out", {"main"}}}});
    seventhslide::render::VirtualCameraSink sink;
    sink.set_microphone_name(QStringLiteral("SeventhSlide CamTest"));
    sink.set_audio(&mixer, "out", true);
    // Not live: no microphone, until the camera itself starts.
    CHECK_FALSE(sink.sending_audio());
    REQUIRE_FALSE(sink.start(QStringLiteral("/dev/no-such-camera"), QSize(640, 360)));
    CHECK_FALSE(sink.sending_audio());
    CHECK(sink.microphone_node().empty());
}

TEST_CASE("A virtual camera offers its output's sound as a microphone beside it",
          "[render][vcam][audio][pipewire]")
{
    const auto devices = list_virtual_camera_devices();
    if (devices.empty() || !seventhslide::audio::pipewire_available()) {
        SKIP("needs a v4l2loopback device and PipeWire");
    }
    seventhslide::audio::AudioEngine engine(seventhslide::audio::AudioEngine::Backend::Null);
    engine.mixer().set_routing({{"main"}, {{"out", {"main"}}}});
    engine.start_timer();

    seventhslide::render::VirtualCameraSink sink;
    sink.set_microphone_name(QStringLiteral("SeventhSlide CamTest"));
    sink.set_audio(&engine.mixer(), "out", true);
    if (!sink.start(devices.front().path, QSize(640, 360))) {
        SKIP("the loopback device would not open");
    }
    CHECK(sink.sending_audio());
    CHECK(sink.microphone_node() == "seventhslide_camtest");
    // Switched off and on: the camera stays up.
    sink.set_audio(&engine.mixer(), "out", false);
    CHECK_FALSE(sink.sending_audio());
    CHECK(sink.is_live());
    sink.set_audio(&engine.mixer(), "out", true);
    CHECK(sink.sending_audio());
    sink.stop();
    CHECK_FALSE(sink.sending_audio());
}
