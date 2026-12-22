#include <catch2/catch_test_macros.hpp>

#include "test_qt_app.hpp"

#include <seventhslide/render/bmd_runtime.hpp>
#include <seventhslide/render/frame_rate.hpp>

#include <QSet>
#include <QString>

#include <chrono>

using seventhslide::render::BmdDisplayModeInfo;
using seventhslide::render::BmdDriverState;
using seventhslide::render::bmd_api_version_text;
using seventhslide::render::bmd_driver_state;
using seventhslide::render::bmd_driver_supported;
using seventhslide::render::bmd_list_devices;
using seventhslide::render::bmd_list_display_modes;
using seventhslide::render::bmd_missing_message;
using seventhslide::render::bmd_no_device_message;
using seventhslide::render::bmd_runtime_available;
using seventhslide::render::bmd_runtime_refresh;
using seventhslide::render::bmd_runtime_state;
using seventhslide::render::bmd_unavailable_message;
using seventhslide::render::bmd_runtime_version;
using seventhslide::render::bmd_sdk_version;
using namespace std::chrono_literals;

// Unlike NDI, Blackmagic has THREE states, and all three have to behave:
//   (a) no driver - CI, and most build machines
//   (b) driver, no card - a developer box with Desktop Video installed
//   (c) driver and a card - the only state that can actually send frames
// Everything below passes in all three.

TEST_CASE("Blackmagic probe is safe with no driver installed", "[render][bmd]")
{
    seventhslide::test::ensure_qt_application();

    const bool available = bmd_runtime_available();
    if (available) {
        // The driver answered, so it must have told us who it is.
        REQUIRE_FALSE(bmd_runtime_version().isEmpty());
    } else {
        if (bmd_runtime_state() == BmdDriverState::Missing) {
            REQUIRE(bmd_runtime_version().isEmpty());
        }
        // State (a), or a driver that cannot be used: enumeration must be
        // empty rather than crash.
        REQUIRE(bmd_list_devices().empty());
    }
}

TEST_CASE("Blackmagic probe is stable across calls and refresh", "[render][bmd]")
{
    seventhslide::test::ensure_qt_application();

    const bool first = bmd_runtime_available();
    REQUIRE(bmd_runtime_available() == first);

    // Refresh must never downgrade a driver already usable, and must not
    // crash when there is nothing to find.
    bmd_runtime_refresh();
    REQUIRE(bmd_runtime_available() >= first);
}

TEST_CASE("Blackmagic messages tell the two failures apart", "[render][bmd]")
{
    // "No driver" and "driver but no card" are different problems with
    // different fixes, so they must never collapse into one string.
    REQUIRE_FALSE(bmd_missing_message().isEmpty());
    REQUIRE_FALSE(bmd_no_device_message().isEmpty());
    REQUIRE(bmd_missing_message() != bmd_no_device_message());
    REQUIRE(bmd_missing_message().contains(QStringLiteral("Desktop Video")));
}

TEST_CASE("enumerated Blackmagic devices are well formed", "[render][bmd]")
{
    seventhslide::test::ensure_qt_application();

    // In state (b) this is legitimately empty and the loop simply does not run.
    QSet<QString> ids;
    for (const auto& d : bmd_list_devices()) {
        REQUIRE_FALSE(d.id.isEmpty());     // the persistence key
        REQUIRE_FALSE(d.label.isEmpty());  // what the operator picks from
        REQUIRE(d.can_output);             // bmd_list_devices filters to outputs
        REQUIRE_FALSE(ids.contains(d.id));  // ids must be unique to be a key
        ids.insert(d.id);
    }
}

TEST_CASE("display modes are only offered for a device that exists", "[render][bmd]")
{
    seventhslide::test::ensure_qt_application();

    REQUIRE(bmd_list_display_modes(QString()).empty());
    REQUIRE(bmd_list_display_modes(QStringLiteral("no-such-device")).empty());

    for (const auto& d : bmd_list_devices()) {
        const auto modes = bmd_list_display_modes(d.id);
        // A device that can output must offer at least one mode to output in.
        REQUIRE_FALSE(modes.empty());
        for (const auto& m : modes) {
            REQUIRE(m.key.size() == 4);  // the mode's four-character code
            REQUIRE_FALSE(m.name.isEmpty());
            REQUIRE(m.width > 0);
            REQUIRE(m.height > 0);
        }
    }
}

// The Linux and macOS copies of the SDK headers are one release: a copy of
// one platform alone fails this on the other platform's build. When the
// release pinned here changes, so may the oldest Desktop Video whose
// interfaces the build calls (bmd_driver_supported).
TEST_CASE("The DeckLink headers built in are SDK 16.6 wherever there are any", "[render][bmd]")
{
#if defined(__linux__) || defined(__APPLE__)
    REQUIRE(bmd_sdk_version() == QStringLiteral("16.6"));
#else
    REQUIRE(bmd_sdk_version().isEmpty());
#endif
}

// A driver answers only the interface ids of its own SDK release and those
// before it; the ones this build calls were last changed in 16.0.
TEST_CASE("A Desktop Video older than 16.0 is refused, and says which it is", "[render][bmd]")
{
    CHECK_FALSE(bmd_driver_supported(0x0a0b0200));  // 10.11.2
    CHECK_FALSE(bmd_driver_supported(0x0f030100));  // 15.3.1
    CHECK(bmd_driver_supported(0x10000000));        // 16.0
    CHECK(bmd_driver_supported(0x10060000));        // 16.6
    CHECK(bmd_driver_supported(0x11000000));        // 17.0
    CHECK(bmd_api_version_text(0x0f030100) == QStringLiteral("15.3.1"));
    CHECK(bmd_api_version_text(0x10060000) == QStringLiteral("16.6.0"));

    // Nothing answered: not installed.
    CHECK(bmd_driver_state(false, 0, false) == BmdDriverState::Missing);
    // Too old, whether or not it would list devices.
    CHECK(bmd_driver_state(true, 0x0f030100, true) == BmdDriverState::Outdated);
    CHECK(bmd_driver_state(true, 0x0a0b0200, false) == BmdDriverState::Outdated);
    // New enough, or of no known version, but no way to list devices.
    CHECK(bmd_driver_state(true, 0x10060000, false) == BmdDriverState::Unanswering);
    CHECK(bmd_driver_state(true, 0, false) == BmdDriverState::Unanswering);
    CHECK(bmd_driver_state(true, 0x10000000, true) == BmdDriverState::Ready);
    CHECK(bmd_driver_state(false, 0, true) == BmdDriverState::Ready);

    const QString old = bmd_unavailable_message(BmdDriverState::Outdated, QStringLiteral("15.3.1"));
    CHECK(old.contains(QStringLiteral("Desktop Video 15.3.1")));
    CHECK(old.contains(QStringLiteral("16.0")));
    CHECK(old.contains(QStringLiteral("restart")));
    const QString silent = bmd_unavailable_message(BmdDriverState::Unanswering, QString());
    CHECK(silent.contains(QStringLiteral("Desktop Video is installed")));
    const QString missing = bmd_unavailable_message(BmdDriverState::Missing, QString());
    CHECK(missing.contains(QStringLiteral("Install")));
    CHECK(missing.contains(QStringLiteral("16.0")));
    // Three problems with three fixes, none of them "no card".
    CHECK(old != silent);
    CHECK(old != missing);
    CHECK(silent != missing);
    CHECK(old != bmd_no_device_message());
    CHECK(bmd_unavailable_message(BmdDriverState::Ready, QStringLiteral("16.6.0")).isEmpty());
}

// Pure arithmetic, so this is the one piece of mode handling that can be
// pinned down on a machine with no hardware at all.
TEST_CASE("a Blackmagic output is fed at its mode's own frame rate", "[render][bmd]")
{
    BmdDisplayModeInfo p30;
    p30.frame_duration = 1001;
    p30.time_scale = 30000;
    REQUIRE(p30.fps() > 29.9);
    REQUIRE(p30.fps() < 30.0);
    REQUIRE(p30.tick_interval() == seventhslide::render::frame_period(29.97));

    BmdDisplayModeInfo p25;
    p25.frame_duration = 1;
    p25.time_scale = 25;
    REQUIRE(p25.fps() == 25.0);
    // The OffscreenSink base assumes ~30 fps; a 25 fps mode must not inherit it.
    REQUIRE(p25.tick_interval() == 40ms);

    BmdDisplayModeInfo p60;
    p60.frame_duration = 1000;
    p60.time_scale = 60000;
    REQUIRE(p60.tick_interval() == seventhslide::render::frame_period(60));

    BmdDisplayModeInfo p5994;
    p5994.frame_duration = 1001;
    p5994.time_scale = 60000;
    REQUIRE(p5994.tick_interval() == seventhslide::render::frame_period(59.94));

    // A driver that reports nothing usable must not divide by zero.
    BmdDisplayModeInfo unknown;
    REQUIRE(unknown.fps() == 0.0);
    REQUIRE(unknown.tick_interval()
            == seventhslide::render::frame_period(seventhslide::render::k_default_frame_rate));
}
