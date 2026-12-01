// DeckLink against a stand-in Desktop Video (tests/fake_decklink): the SDK's
// own dispatch loads it as it would the driver, so discovery, the output's
// formats, keyer and sound, the input, unplugging, and a driver too old or
// not answering all run through the calls a real card gets, with no card.
//
// The dispatch loads the driver once per process, so each case loads its
// stand-in first and runs in a process of its own, as ctest runs them. A
// second case in one process is skipped.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "fake_decklink/fake_decklink.hpp"
#include "test_qt_app.hpp"
#include "test_wait.hpp"

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/render/bmd_input.hpp>
#include <seventhslide/render/bmd_output.hpp>
#include <seventhslide/render/bmd_runtime.hpp>
#include <seventhslide/render/destination.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QColor>
#include <QImage>
#include <QSize>
#include <QString>

#include <dlfcn.h>

#include <atomic>
#include <cstdlib>
#include <cstdint>
#include <string>

using seventhslide::render::BmdDriverState;
using seventhslide::render::BmdReceiver;
using seventhslide::render::BmdSink;
using seventhslide::render::DestinationKind;
using seventhslide::render::bmd_list_devices;
using seventhslide::render::bmd_list_display_modes;
using seventhslide::render::bmd_list_input_devices;
using seventhslide::render::bmd_missing_message;
using seventhslide::render::bmd_no_device_message;
using seventhslide::render::bmd_runtime_available;
using seventhslide::render::bmd_runtime_path;
using seventhslide::render::bmd_runtime_refresh;
using seventhslide::render::bmd_runtime_state;
using seventhslide::render::bmd_runtime_version;
using seventhslide::render::bmd_unavailable_message;
using seventhslide::render::destination_kind_available;
using seventhslide::test::wait_until;

namespace {

constexpr std::uint32_t k_1080p5994 = 0x48703539;  // 'Hp59'
constexpr std::uint32_t k_1080i5994 = 0x48693539;  // 'Hi59'
constexpr std::uint32_t k_bgra = 0x42475241;       // 'BGRA'
constexpr std::uint32_t k_yuv = 0x32767579;        // '2vuy'
const QString k_device = QStringLiteral("fake:1");
const QString k_name = QStringLiteral("Fake DeckLink (1)");

/// The stand-in's controls (fake_decklink.hpp), found in the library loaded.
struct FakeDriver {
    decltype(&fake_decklink_log) log = nullptr;
    decltype(&fake_decklink_plug) plug = nullptr;
    decltype(&fake_decklink_send_frame) send_frame = nullptr;
    decltype(&fake_decklink_signal) signal = nullptr;
};

/// Loads the stand-in at ``path`` (one of the SEVENTHSLIDE_FAKE_DECKLINK_
/// paths) as this process's Desktop Video, before anything probes for one:
/// the dispatch then finds it by its name, libDeckLinkAPI.so.
FakeDriver load_driver(const char* path)
{
    static std::string loaded;
    if (!loaded.empty()) {
        SKIP("the stand-in Desktop Video " << loaded << " is loaded already: run one case a process");
    }
    void* handle = ::dlopen(path, RTLD_NOW | RTLD_GLOBAL);
    if (handle == nullptr) {
        FAIL(path << ": " << ::dlerror());
    }
    loaded = path;
    seventhslide::test::ensure_qt_application();

    FakeDriver out;
    out.log = reinterpret_cast<decltype(out.log)>(::dlsym(handle, "fake_decklink_log"));
    out.plug = reinterpret_cast<decltype(out.plug)>(::dlsym(handle, "fake_decklink_plug"));
    out.send_frame =
        reinterpret_cast<decltype(out.send_frame)>(::dlsym(handle, "fake_decklink_send_frame"));
    out.signal = reinterpret_cast<decltype(out.signal)>(::dlsym(handle, "fake_decklink_signal"));
    REQUIRE(out.log != nullptr);
    REQUIRE(out.plug != nullptr);
    REQUIRE(out.send_frame != nullptr);
    REQUIRE(out.signal != nullptr);
    return out;
}

/// Within a step or two of rounding.
bool near(int value, int expected)
{
    return std::abs(value - expected) <= 2;
}

bool near(const QColor& c, int r, int g, int b)
{
    return near(c.red(), r) && near(c.green(), g) && near(c.blue(), b);
}

/// One frame of a single colour, filling a 1920x1080 canvas.
seventhslide::scene::SharedSceneFrame solid(const char* color)
{
    seventhslide::scene::SceneFrame frame;
    frame.canvas_width = 1920;
    frame.canvas_height = 1080;
    frame.background.type = seventhslide::layout::BackgroundType::Color;
    frame.background.color = color;
    return seventhslide::scene::share_frame(frame);
}

/// A mixer with one output, "out", on its own timer.
struct Mixer {
    seventhslide::audio::AudioEngine engine{seventhslide::audio::AudioEngine::Backend::Null};
    Mixer()
    {
        engine.mixer().set_routing({{"main"}, {{"out", {"main"}}}});
        engine.start_timer();
    }
    Mixer(const Mixer&) = delete;
    Mixer& operator=(const Mixer&) = delete;
    ~Mixer() { engine.stop(); }
};

/// A driver that cannot be used greys Blackmagic out everywhere, with the
/// one reason its state gives, and never touches a card.
void check_unusable(const FakeDriver& fake, BmdDriverState state, const QString& version)
{
    CHECK_FALSE(bmd_runtime_available());
    CHECK(bmd_runtime_state() == state);
    CHECK(bmd_runtime_version() == version);
    CHECK(bmd_runtime_path().endsWith(QStringLiteral("/libDeckLinkAPI.so")));
    const QString reason = bmd_unavailable_message(state, version);
    CHECK(bmd_missing_message() == reason);
    CHECK_FALSE(destination_kind_available(DestinationKind::Bmd));
    CHECK(bmd_list_devices().empty());
    CHECK(bmd_list_input_devices().empty());
    CHECK(bmd_list_display_modes(k_device).empty());

    BmdSink sink;
    CHECK_FALSE(sink.start(k_device, QSize(1920, 1080)));
    CHECK(sink.last_error() == reason);
    const BmdReceiver receiver(k_name, {});
    CHECK_FALSE(receiver.available());
    CHECK(receiver.problem() == reason);

    // Looking again finds the same driver: it is updated only by a restart.
    bmd_runtime_refresh();
    CHECK(bmd_runtime_state() == state);
    CHECK(fake.log().live_objects == 0);
}

}  // namespace

TEST_CASE("A Desktop Video 16.6 with a card lists it, its modes and its keyer", "[render][bmd]")
{
    const FakeDriver fake = load_driver(SEVENTHSLIDE_FAKE_DECKLINK_CURRENT);

    REQUIRE(bmd_runtime_available());
    CHECK(bmd_runtime_state() == BmdDriverState::Ready);
    CHECK(bmd_runtime_version() == QStringLiteral("16.6.0"));
    CHECK(bmd_runtime_path() == QString::fromUtf8(SEVENTHSLIDE_FAKE_DECKLINK_CURRENT));
    CHECK(destination_kind_available(DestinationKind::Bmd));

    const auto devices = bmd_list_devices();
    REQUIRE(devices.size() == 1);
    const auto& card = devices.front();
    CHECK(card.id == k_device);
    CHECK(card.name == k_name);
    CHECK(card.model == QStringLiteral("Fake DeckLink"));
    CHECK(card.label == QStringLiteral("Fake DeckLink (1) · Fake DeckLink"));
    CHECK(card.can_output);
    CHECK(card.can_capture);
    CHECK(card.supports_internal_key);
    CHECK_FALSE(card.supports_external_key);

    const auto inputs = bmd_list_input_devices();
    REQUIRE(inputs.size() == 1);
    CHECK(inputs.front().name == k_name);

    const auto modes = bmd_list_display_modes(k_device);
    REQUIRE(modes.size() == 2);
    CHECK(modes[0].key == QStringLiteral("Hp59"));
    CHECK(modes[0].name == QStringLiteral("1080p59.94"));
    CHECK(modes[0].width == 1920);
    CHECK(modes[0].height == 1080);
    CHECK(modes[0].fps() == Catch::Approx(59.94).epsilon(0.001));
    CHECK_FALSE(modes[0].interlaced);
    CHECK(modes[1].key == QStringLiteral("Hi59"));
    CHECK(modes[1].interlaced);

    // Every object the driver handed out was released.
    CHECK(fake.log().live_objects == 0);
}

TEST_CASE("A Blackmagic output sends BGRA keyed over the card's input, with its sound",
          "[render][bmd][audio]")
{
    const FakeDriver fake = load_driver(SEVENTHSLIDE_FAKE_DECKLINK_CURRENT);
    Mixer mixer;

    {
        BmdSink sink;
        sink.set_mode_key(QStringLiteral("Hp59"));
        sink.set_alpha_enabled(true);
        sink.set_audio(&mixer.engine.mixer(), "out", true);
        REQUIRE(sink.start(k_device, QSize(1280, 720)));
        CHECK(sink.output_size() == QSize(1920, 1080));
        CHECK(sink.keying_active());
        CHECK(sink.sending_audio());
        CHECK(sink.status().mode_name == QStringLiteral("1080p59.94"));

        auto log = fake.log();
        CHECK(log.output_mode == k_1080p5994);
        CHECK(log.output_format == k_bgra);
        CHECK(log.keyer == 1);
        CHECK(log.keyer_level == 255);
        CHECK(log.audio_channels == 2);

        // Red, opaque, in the card's B, G, R, A order. The first frames shown
        // may be the empty picture from before this one.
        sink.present(solid("#ff0000"));
        REQUIRE(wait_until(
            [&] {
                const auto shown = fake.log();
                return shown.first_bytes[2] == 0xff && shown.first_bytes[3] == 0xff;
            },
            10000));
        log = fake.log();
        CHECK(log.first_bytes[0] == 0x00);
        CHECK(log.first_bytes[1] == 0x00);
        REQUIRE(wait_until([&] { return fake.log().audio_frames_written > 0; }, 10000));
        sink.stop();
    }

    const auto log = fake.log();
    CHECK(log.access_faults == 0);
    CHECK(log.output_mode == 0);
    CHECK(log.keyer == 0);
    CHECK(log.audio_channels == 0);
    CHECK(log.live_objects == 0);
}

TEST_CASE("A mode the card plays only in YUV is sent as 8-bit YUV, unkeyed", "[render][bmd]")
{
    const FakeDriver fake = load_driver(SEVENTHSLIDE_FAKE_DECKLINK_CURRENT);

    {
        BmdSink sink;
        sink.set_mode_key(QStringLiteral("Hi59"));
        sink.set_alpha_enabled(true);
        REQUIRE(sink.start(k_device, QSize(1920, 1080)));
        // Alpha needs BGRA, which this mode is not played in.
        CHECK_FALSE(sink.keying_active());
        CHECK(fake.log().output_mode == k_1080i5994);
        CHECK(fake.log().output_format == k_yuv);
        CHECK(fake.log().keyer == 0);

        // White in 4:2:2: U, Y, V, Y at video range. The first frames shown
        // may be the empty picture from before this one.
        sink.present(solid("#ffffff"));
        REQUIRE(wait_until([&] { return near(fake.log().first_bytes[1], 235); }, 10000));
        const auto log = fake.log();
        CHECK(near(log.first_bytes[0], 128));
        CHECK(near(log.first_bytes[2], 128));
        CHECK(near(log.first_bytes[3], 235));
        sink.stop();
    }
    CHECK(fake.log().access_faults == 0);
    CHECK(fake.log().live_objects == 0);
}

TEST_CASE("A Blackmagic card unplugged while live goes from the list, and the output stops cleanly",
          "[render][bmd]")
{
    const FakeDriver fake = load_driver(SEVENTHSLIDE_FAKE_DECKLINK_CURRENT);

    {
        BmdSink sink;
        sink.set_mode_key(QStringLiteral("Hp59"));
        REQUIRE(sink.start(k_device, QSize(1920, 1080)));
        sink.present(solid("#00ff00"));
        REQUIRE(wait_until([&] { return fake.log().frames_shown > 0; }, 10000));

        fake.plug(0);
        CHECK(bmd_list_devices().empty());
        // What was opened on it keeps running and refuses frames, until it is
        // stopped.
        const int shown = fake.log().frames_shown;
        sink.present(solid("#0000ff"));
        CHECK(sink.is_live());
        sink.stop();
        CHECK(fake.log().frames_shown == shown);

        // Started again while it is gone: the operator is told there is no card.
        CHECK_FALSE(sink.start(k_device, QSize(1920, 1080)));
        CHECK(sink.last_error() == bmd_no_device_message());

        // Plugged back in, it is found again.
        fake.plug(1);
        REQUIRE(bmd_list_devices().size() == 1);
        REQUIRE(sink.start(k_device, QSize(1920, 1080)));
        sink.stop();
    }
    CHECK(fake.log().output_mode == 0);
    CHECK(fake.log().access_faults == 0);
    CHECK(fake.log().live_objects == 0);
}

TEST_CASE("A DeckLink input follows its signal and hands on its pictures and sound",
          "[render][bmd][live]")
{
    const FakeDriver fake = load_driver(SEVENTHSLIDE_FAKE_DECKLINK_CURRENT);

    {
        std::atomic<int> arrived{0};
        BmdReceiver receiver(k_name, [&arrived] { ++arrived; });
        REQUIRE(receiver.available());
        CHECK(receiver.problem() == QStringLiteral("Waiting for a signal on “%1”.").arg(k_name));
        auto log = fake.log();
        CHECK(log.input_mode == k_1080i5994);
        CHECK(log.input_format == k_yuv);
        CHECK(log.input_audio_channels == 2);
        CHECK(log.input_streaming);

        // White, in 4:2:2.
        REQUIRE(fake.send_frame(235, 128, 128) == 1);
        CHECK(arrived == 1);
        CHECK(receiver.problem().isEmpty());
        CHECK(receiver.stats().frames == 1);
        CHECK(receiver.stats().size == QSize(2, 2));
        const QImage white = receiver.frame();
        REQUIRE_FALSE(white.isNull());
        CHECK(near(white.pixelColor(0, 0), 255, 255, 255));
        // Its sound went to the source the mixer reads.
        CHECK(receiver.sound().buffer().fill() > 0);

        // The signal turns to 1080p59.94 in RGB: the input follows it.
        REQUIRE(fake.signal(k_1080p5994, 1) == 1);
        log = fake.log();
        CHECK(log.input_mode == k_1080p5994);
        CHECK(log.input_format == k_bgra);
        CHECK(log.input_streaming);
        CHECK(receiver.stats().frame_rate == Catch::Approx(59.94).epsilon(0.001));

        // Blue 0x10, green 0x20, red 0x30.
        REQUIRE(fake.send_frame(0x10, 0x20, 0x30) == 1);
        CHECK(arrived == 2);
        CHECK(receiver.frame().pixelColor(1, 1) == QColor(0x30, 0x20, 0x10));
    }

    const auto log = fake.log();
    CHECK_FALSE(log.input_streaming);
    CHECK(log.input_mode == 0);
    CHECK(log.input_audio_channels == 0);
    CHECK(log.access_faults == 0);
    CHECK(log.live_objects == 0);
}

TEST_CASE("A Desktop Video older than 16.0 greys Blackmagic out and says to update it",
          "[render][bmd]")
{
    const FakeDriver fake = load_driver(SEVENTHSLIDE_FAKE_DECKLINK_OLD);
    check_unusable(fake, BmdDriverState::Outdated, QStringLiteral("15.3.1"));
    CHECK(bmd_missing_message().contains(QStringLiteral("16.0")));
}

TEST_CASE("A Desktop Video too old for this build's way of listing cards is refused by its version",
          "[render][bmd]")
{
    const FakeDriver fake = load_driver(SEVENTHSLIDE_FAKE_DECKLINK_ANCIENT);
    check_unusable(fake, BmdDriverState::Outdated, QStringLiteral("10.11.2"));
}

TEST_CASE("A Desktop Video that does not answer says so, not that it is missing", "[render][bmd]")
{
    const FakeDriver fake = load_driver(SEVENTHSLIDE_FAKE_DECKLINK_SILENT);
    check_unusable(fake, BmdDriverState::Unanswering, QStringLiteral("16.6.0"));
}
