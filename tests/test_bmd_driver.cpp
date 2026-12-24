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
#include "pixel_compare.hpp"
#include "test_qt_app.hpp"
#include "test_wait.hpp"

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/audio/stream_source.hpp>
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
#include <type_traits>

using seventhslide::audio::StreamSource;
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
using seventhslide::render::bmd_runtime_refresh;
using seventhslide::render::bmd_runtime_state;
using seventhslide::render::bmd_runtime_version;
using seventhslide::render::bmd_unavailable_message;
using seventhslide::render::destination_kind_available;
using seventhslide::test::nearly_rgb;
using seventhslide::test::wait_until;

namespace {

constexpr std::uint32_t k_1080p5994 = 0x48703539;  // 'Hp59'
constexpr std::uint32_t k_1080i5994 = 0x48693539;  // 'Hi59'
/// bmdModeUnknown: a card that cannot tell its input's mode says this.
constexpr std::uint32_t k_mode_unknown = 0x69756E6B;  // 'iunk'
constexpr std::uint32_t k_bgra = 0x42475241;       // 'BGRA'
constexpr std::uint32_t k_yuv = 0x32767579;        // '2vuy'
/// bmdInternalKeyingUsesAncillaryDataFromInputSignal
constexpr std::uint32_t k_ancillary_from_input = 0x696B6169;  // 'ikai'
const QString k_device = QStringLiteral("fake:1");
const QString k_name = QStringLiteral("Fake DeckLink (1)");

/// The stand-in's controls (fake_decklink.hpp), found in the library loaded.
struct FakeDriver {
    decltype(&fake_decklink_log) log = nullptr;
    decltype(&fake_decklink_plug) plug = nullptr;
    decltype(&fake_decklink_send_frame) send_frame = nullptr;
    decltype(&fake_decklink_signal) signal = nullptr;
    decltype(&fake_decklink_set_keyers) set_keyers = nullptr;
    decltype(&fake_decklink_set_keyable) set_keyable = nullptr;
    decltype(&fake_decklink_refuse_keyer) refuse_keyer = nullptr;
    decltype(&fake_decklink_set_input) set_input = nullptr;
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

    const auto find = [handle](auto& to, const char* name) {
        INFO(name);
        to = reinterpret_cast<std::remove_reference_t<decltype(to)>>(::dlsym(handle, name));
        REQUIRE(to != nullptr);
    };
    FakeDriver out;
    find(out.log, "fake_decklink_log");
    find(out.plug, "fake_decklink_plug");
    find(out.send_frame, "fake_decklink_send_frame");
    find(out.signal, "fake_decklink_signal");
    find(out.set_keyers, "fake_decklink_set_keyers");
    find(out.set_keyable, "fake_decklink_set_keyable");
    find(out.refuse_keyer, "fake_decklink_refuse_keyer");
    find(out.set_input, "fake_decklink_set_input");
    return out;
}

/// Within a step or two of rounding.
bool near(int value, int expected)
{
    return std::abs(value - expected) <= 2;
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

/// A 1920x1080 frame with nothing on it: transparent where it is keyed.
seventhslide::scene::SharedSceneFrame empty()
{
    seventhslide::scene::SceneFrame frame;
    frame.canvas_width = 1920;
    frame.canvas_height = 1080;
    frame.background.type = seventhslide::layout::BackgroundType::Transparent;
    return seventhslide::scene::share_frame(frame);
}

/// The first pixel of the last frame shown is ``b``, ``g``, ``r``, ``a``.
bool shows(const FakeDeckLinkLog& log, int b, int g, int r, int a)
{
    return log.first_bytes[0] == b && log.first_bytes[1] == g && log.first_bytes[2] == r
           && log.first_bytes[3] == a;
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

/// A 1080p59.94 output asked to key, ``external``ly or over its input, sends
/// its picture over black instead, with the keyer off, and says ``reason``.
void check_unkeyed(const FakeDriver& fake, const QString& reason, bool external = false)
{
    INFO(reason.toStdString());
    BmdSink sink;
    sink.set_mode_key(QStringLiteral("Hp59"));
    sink.set_alpha_enabled(true);
    sink.set_external_key(external);
    // The driver's log holds the frames of the outputs before this one too.
    const int before = fake.log().frames_shown;
    REQUIRE(sink.start(k_device, QSize(1920, 1080)));
    CHECK_FALSE(sink.keying_active());
    CHECK(sink.status().error == reason);
    sink.present(empty());
    REQUIRE(wait_until(
        [&] {
            const auto log = fake.log();
            return log.frames_shown > before && shows(log, 0, 0, 0, 0xff);
        },
        10000));
    CHECK(fake.log().keyer == 0);
    sink.stop();
}

/// A driver that cannot be used greys Blackmagic out everywhere, with the
/// one reason its state gives, and never touches a card.
void check_unusable(const FakeDriver& fake, BmdDriverState state, const QString& version)
{
    CHECK_FALSE(bmd_runtime_available());
    CHECK(bmd_runtime_state() == state);
    CHECK(bmd_runtime_version() == version);
    const QString reason = bmd_unavailable_message(state, version);
    CHECK(bmd_missing_message() == reason);
    CHECK_FALSE(destination_kind_available(DestinationKind::Bmd));
    CHECK(bmd_list_devices().empty());
    CHECK(bmd_list_input_devices().empty());
    CHECK(bmd_list_display_modes(k_device).empty());

    BmdSink sink;
    CHECK_FALSE(sink.start(k_device, QSize(1920, 1080)));
    CHECK(sink.last_error() == reason);
    StreamSource sound;
    const BmdReceiver receiver(k_name, {}, sound);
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
    REQUIRE(modes.size() == 3);
    for (const auto& mode : modes) {
        CHECK(mode.width == 1920);
        CHECK(mode.height == 1080);
    }
    CHECK(modes[0].key == QStringLiteral("Hp59"));
    CHECK(modes[0].name == QStringLiteral("1080p59.94"));
    CHECK(modes[0].fps() == Catch::Approx(59.94).epsilon(0.001));
    CHECK_FALSE(modes[0].interlaced);
    CHECK(modes[0].can_key);
    CHECK(modes[1].key == QStringLiteral("Hi59"));
    CHECK(modes[1].interlaced);
    // Played only in YUV, which the keyer does not take.
    CHECK_FALSE(modes[1].can_key);
    CHECK(modes[2].key == QStringLiteral("Hp29"));
    CHECK(modes[2].can_key);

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
        REQUIRE(sink.start(k_device, QSize(1024, 768)));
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

        // The mode is fixed: another canvas size never drops a live output.
        sink.present(
            seventhslide::scene::share_frame({.canvas_width = 1280, .canvas_height = 720}));
        CHECK(sink.is_live());
        CHECK(sink.output_size() == QSize(1920, 1080));
        // The sound alone goes off and on again.
        sink.set_audio(&mixer.engine.mixer(), "out", false);
        CHECK_FALSE(sink.sending_audio());
        CHECK(sink.is_live());
        sink.set_audio(&mixer.engine.mixer(), "out", true);
        CHECK(sink.sending_audio());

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
        CHECK(sink.status().error.isEmpty());
        sink.stop();
        CHECK_FALSE(sink.is_live());
        CHECK_FALSE(sink.sending_audio());
    }

    const auto log = fake.log();
    CHECK(log.access_faults == 0);
    CHECK(log.output_mode == 0);
    // Nothing keyed was left on the card: a clear frame went before the keyer
    // was turned off.
    CHECK(shows(log, 0, 0, 0, 0));
    CHECK(log.keyer == 0);
    CHECK(log.audio_channels == 0);
    CHECK(log.live_objects == 0);
}

TEST_CASE("A Blackmagic output with no mode its card has opens in 1080p, and holds the card",
          "[render][bmd]")
{
    const FakeDriver fake = load_driver(SEVENTHSLIDE_FAKE_DECKLINK_CURRENT);

    // None chosen, and one this card does not offer.
    for (const char* key : {"", "4k60"}) {
        INFO("mode '" << key << "'");
        BmdSink sink;
        sink.set_mode_key(QString::fromLatin1(key));
        REQUIRE(sink.start(k_device, QSize(1280, 720)));
        CHECK(sink.active_mode().key == QStringLiteral("Hp59"));
        CHECK(fake.log().output_mode == k_1080p5994);

        // Another output is refused the card, and told why; this one goes on.
        BmdSink second;
        CHECK_FALSE(second.start(k_device, QSize(1920, 1080)));
        CHECK(second.last_error().contains(QStringLiteral("already be using this device")));
        CHECK(sink.is_live());
        CHECK(fake.log().output_mode == k_1080p5994);
    }
    CHECK(fake.log().output_mode == 0);
    CHECK(fake.log().access_faults == 0);
    CHECK(fake.log().live_objects == 0);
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
        CHECK(sink.status().error
              == QStringLiteral("This Blackmagic device cannot key in 1080i59.94."));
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
        // It says the card stopped taking pictures, until it takes them again.
        REQUIRE(wait_until([&] { return !sink.status().error.isEmpty(); }, 10000));
        CHECK(sink.status().error.contains(QStringLiteral("stopped taking pictures")));
        CHECK(fake.log().frames_shown == shown);
        fake.plug(1);
        REQUIRE(wait_until([&] { return sink.status().error.isEmpty(); }, 10000));
        fake.plug(0);
        sink.stop();

        // Started again while it is gone: the operator is told there is no card.
        CHECK_FALSE(sink.start(k_device, QSize(1920, 1080)));
        CHECK(sink.last_error() == bmd_no_device_message());

        // Plugged back in, it is found again.
        fake.plug(1);
        REQUIRE(bmd_list_devices().size() == 1);
        REQUIRE(sink.start(k_device, QSize(1920, 1080)));
        CHECK(sink.status().error.isEmpty());
        sink.stop();
    }
    CHECK(fake.log().output_mode == 0);
    CHECK(fake.log().access_faults == 0);
    CHECK(fake.log().live_objects == 0);
}

TEST_CASE("A Blackmagic output keys and stops keying while it runs, never opening the card again",
          "[render][bmd]")
{
    const FakeDriver fake = load_driver(SEVENTHSLIDE_FAKE_DECKLINK_CURRENT);

    {
        BmdSink sink;
        sink.set_mode_key(QStringLiteral("Hp59"));
        REQUIRE(sink.start(k_device, QSize(1920, 1080)));
        CHECK_FALSE(sink.keying_active());
        CHECK(fake.log().keyer == 0);

        // Not keyed, nothing on it is opaque black.
        sink.present(empty());
        REQUIRE(wait_until([&] { return shows(fake.log(), 0, 0, 0, 0xff); }, 10000));

        // Keyed: the keyer turns on and the picture is transparent.
        sink.set_alpha_enabled(true);
        REQUIRE(wait_until(
            [&] {
                const auto log = fake.log();
                return log.keyer == 1 && shows(log, 0, 0, 0, 0) && sink.keying_active();
            },
            10000));
        CHECK(fake.log().keyer_level == 255);
        sink.present(solid("#ff0000"));
        REQUIRE(wait_until([&] { return shows(fake.log(), 0, 0, 0xff, 0xff); }, 10000));
        // Sent with its alpha, not over black.
        sink.present(empty());
        REQUIRE(wait_until([&] { return shows(fake.log(), 0, 0, 0, 0); }, 10000));

        // Off and on again in one turn: the picture asked for in between is
        // painted over black, and reaches the card while it still keys. It
        // is never shown there; the one painted for the keyer follows.
        sink.set_alpha_enabled(false);
        sink.present(empty());
        sink.set_alpha_enabled(true);
        seventhslide::test::run_events_for(200);
        REQUIRE(wait_until(
            [&] { return fake.log().keyer == 1 && shows(fake.log(), 0, 0, 0, 0); }, 10000));
        CHECK(fake.log().opaque_black_keyed == 0);

        // Off again: opaque black once more.
        sink.set_alpha_enabled(false);
        REQUIRE(wait_until(
            [&] {
                const auto log = fake.log();
                return log.keyer == 0 && shows(log, 0, 0, 0, 0xff) && !sink.keying_active();
            },
            10000));

        // No picture painted over black was ever keyed over the program, and
        // the card was opened once, at the start.
        CHECK(fake.log().opaque_black_keyed == 0);
        CHECK(fake.log().video_enables == 1);
        CHECK(fake.log().output_mode == k_1080p5994);
        sink.stop();
    }
    CHECK(fake.log().access_faults == 0);
    CHECK(fake.log().live_objects == 0);
}

TEST_CASE("A Blackmagic output sends fill and key, shaped or not, and turns to keying over its "
          "input while it runs",
          "[render][bmd]")
{
    const FakeDriver fake = load_driver(SEVENTHSLIDE_FAKE_DECKLINK_CURRENT);
    // The first pixel shown is red ``r`` at alpha ``a``, within rounding.
    const auto red = [&fake](int r, int a) {
        const auto log = fake.log();
        return log.first_bytes[0] == 0 && log.first_bytes[1] == 0
               && near(log.first_bytes[2], r) && near(log.first_bytes[3], a);
    };

    fake.set_keyers(1, 1);
    {
        BmdSink sink;
        sink.set_mode_key(QStringLiteral("Hp59"));
        sink.set_alpha_enabled(true);
        sink.set_external_key(true);
        REQUIRE(sink.start(k_device, QSize(1920, 1080)));
        // Keyed over its input, the card would pass the input's captions on.
        CHECK(fake.log().ancillary_source == k_ancillary_from_input);
        sink.present(empty());
        REQUIRE(wait_until(
            [&] {
                return fake.log().keyer == 2 && sink.keying_active()
                       && shows(fake.log(), 0, 0, 0, 0);
            },
            10000));

        // Shaped: half see-through red is half red over black, at half key.
        sink.present(solid("#80ff0000"));
        REQUIRE(wait_until([&] { return red(128, 128); }, 10000));
        // Unshaped, at once: full red at half key.
        sink.set_premultiplied_fill(false);
        REQUIRE(wait_until([&] { return red(255, 128); }, 10000));
        sink.set_premultiplied_fill(true);
        REQUIRE(wait_until([&] { return red(128, 128); }, 10000));

        // Over the card's input instead, at once: straight alpha, whatever
        // the fill's shape.
        sink.set_external_key(false);
        REQUIRE(wait_until(
            [&] { return fake.log().keyer == 1 && sink.keying_active() && red(255, 128); },
            10000));
        CHECK(sink.status().error.isEmpty());

        // Each way, a picture with nothing on it stays clear: nothing opaque
        // is keyed over the program as the keyer changes kind.
        sink.present(empty());
        REQUIRE(wait_until([&] { return shows(fake.log(), 0, 0, 0, 0); }, 10000));
        sink.set_external_key(true);
        REQUIRE(wait_until(
            [&] { return fake.log().keyer == 2 && shows(fake.log(), 0, 0, 0, 0); }, 10000));
        sink.set_external_key(false);
        REQUIRE(wait_until(
            [&] { return fake.log().keyer == 1 && shows(fake.log(), 0, 0, 0, 0); }, 10000));
        CHECK(fake.log().opaque_black_keyed == 0);
        CHECK(fake.log().video_enables == 1);
        sink.stop();
    }
    {
        // A keyer that will not send fill and key still keys over the input.
        fake.refuse_keyer(2);
        BmdSink sink;
        sink.set_mode_key(QStringLiteral("Hp59"));
        sink.set_alpha_enabled(true);
        sink.set_external_key(true);
        REQUIRE(sink.start(k_device, QSize(1920, 1080)));
        CHECK_FALSE(sink.keying_active());
        CHECK(sink.status().error
              == QStringLiteral("The Blackmagic device's keyer would not turn on."));
        sink.set_external_key(false);
        REQUIRE(wait_until(
            [&] { return fake.log().keyer == 1 && sink.keying_active(); }, 10000));
        CHECK(sink.status().error.isEmpty());
        sink.stop();
        fake.refuse_keyer(0);
    }
    // Let go with the card: the driver's own setting again.
    CHECK(fake.log().ancillary_source == 0);
    // Fill and key from a card that keys over its input alone.
    fake.set_keyers(1, 0);
    check_unkeyed(fake, QStringLiteral("This Blackmagic device cannot send fill and key."), true);
    CHECK(fake.log().access_faults == 0);
    CHECK(fake.log().live_objects == 0);
}

TEST_CASE("A Blackmagic output keying over its input says when there is nothing there it can "
          "key over",
          "[render][bmd]")
{
    const FakeDriver fake = load_driver(SEVENTHSLIDE_FAKE_DECKLINK_CURRENT);
    const QString no_signal =
        QStringLiteral("There is no signal on the Blackmagic device's input to key over.");
    const auto not_in = [](const char* mode) {
        return QStringLiteral("The Blackmagic device's input is not in %1, so it cannot key over it.")
            .arg(QLatin1String(mode));
    };

    fake.set_keyers(1, 1);
    {
        BmdSink sink;
        int changes = 0;
        QObject::connect(&sink, &BmdSink::statusChanged, [&changes] { ++changes; });
        sink.set_mode_key(QStringLiteral("Hp59"));
        sink.set_alpha_enabled(true);
        fake.set_input(1, k_1080p5994);
        REQUIRE(sink.start(k_device, QSize(1920, 1080)));
        sink.present(empty());
        REQUIRE(wait_until([&] { return fake.log().keyer == 1 && sink.keying_active(); }, 10000));
        CHECK(sink.status().error.isEmpty());

        // The signal goes: said, and the list told; gone once it is back.
        REQUIRE(wait_until([&] { return changes > 0; }, 10000));  // the keyer turning on
        changes = 0;
        fake.set_input(0, k_mode_unknown);
        REQUIRE(wait_until([&] { return sink.status().error == no_signal && changes > 0; },
                           10000));
        fake.set_input(1, k_1080p5994);
        REQUIRE(wait_until([&] { return sink.status().error.isEmpty(); }, 10000));
        // A signal in another mode.
        fake.set_input(1, k_1080i5994);
        REQUIRE(wait_until([&] { return sink.status().error == not_in("1080p59.94"); }, 10000));
        // A mode the card cannot tell says nothing: never a warning on a guess.
        fake.set_input(1, k_mode_unknown);
        REQUIRE(wait_until([&] { return sink.status().error.isEmpty(); }, 10000));

        // Fill and key does not take the input.
        fake.set_input(0, k_mode_unknown);
        sink.set_external_key(true);
        REQUIRE(wait_until([&] { return fake.log().keyer == 2 && sink.keying_active(); }, 10000));
        CHECK(sink.status().error.isEmpty());
        sink.stop();
    }
    {
        // 1080p29.97 keys over 1080i59.94: the same picture, as PsF.
        BmdSink sink;
        sink.set_mode_key(QStringLiteral("Hp29"));
        sink.set_alpha_enabled(true);
        fake.set_input(1, k_1080p5994);
        REQUIRE(sink.start(k_device, QSize(1920, 1080)));
        sink.present(empty());
        REQUIRE(wait_until([&] { return sink.status().error == not_in("1080p29.97"); }, 10000));
        fake.set_input(1, k_1080i5994);
        REQUIRE(wait_until([&] { return sink.status().error.isEmpty(); }, 10000));
        CHECK(sink.keying_active());
        sink.stop();
    }
    fake.set_input(-1, k_mode_unknown);
}

TEST_CASE("A Blackmagic card or mode that cannot key sends the picture over black and says why",
          "[render][bmd]")
{
    const FakeDriver fake = load_driver(SEVENTHSLIDE_FAKE_DECKLINK_CURRENT);

    // Each in turn, not as sections: a case loads its driver once.
    // A mode the card does not key in.
    fake.set_keyable(0);
    const auto modes = bmd_list_display_modes(k_device);
    REQUIRE(modes.size() == 3);
    CHECK_FALSE(modes[0].can_key);
    check_unkeyed(fake, QStringLiteral("This Blackmagic device cannot key in 1080p59.94."));
    fake.set_keyable(1);

    // A card with no keyer over its input.
    fake.set_keyers(0, 1);
    const auto devices = bmd_list_devices();
    REQUIRE(devices.size() == 1);
    CHECK_FALSE(devices.front().supports_internal_key);
    CHECK(devices.front().supports_external_key);
    check_unkeyed(fake, QStringLiteral("This Blackmagic device cannot key over its input."));
    fake.set_keyers(1, 0);

    // A keyer that will not turn on.
    fake.refuse_keyer(1);
    check_unkeyed(fake, QStringLiteral("The Blackmagic device's keyer would not turn on."));
    fake.refuse_keyer(0);

    CHECK(fake.log().access_faults == 0);
    CHECK(fake.log().live_objects == 0);
}

TEST_CASE("A DeckLink input follows its signal and hands on its pictures and sound",
          "[render][bmd][live]")
{
    const FakeDriver fake = load_driver(SEVENTHSLIDE_FAKE_DECKLINK_CURRENT);

    {
        std::atomic<int> arrived{0};
        StreamSource sound;
        BmdReceiver receiver(k_name, [&arrived] { ++arrived; }, sound);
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
        CHECK(nearly_rgb(white.pixel(0, 0), 255, 255, 255, 2));
        // Its sound went to the source the mixer reads.
        CHECK(sound.buffer().fill() > 0);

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
