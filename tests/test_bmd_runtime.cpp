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
using namespace std::chrono_literals;

// These pass with no driver, with a driver but no card, and with a card.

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
        // No driver, or one that cannot be used: enumeration must be empty
        // rather than crash.
        REQUIRE(bmd_list_devices().empty());
    }

    // Looking again finds the same, and must not crash when there is nothing
    // to find.
    bmd_runtime_refresh();
    REQUIRE(bmd_runtime_available() == available);
}

TEST_CASE("Blackmagic messages tell the two failures apart", "[render][bmd]")
{
    // "No driver" and "driver but no card" are different problems with
    // different fixes, so they must never collapse into one string.
    REQUIRE_FALSE(bmd_no_device_message().isEmpty());
    REQUIRE(bmd_missing_message() != bmd_no_device_message());
    REQUIRE(bmd_missing_message().contains(QStringLiteral("Desktop Video")));
}

TEST_CASE("enumerated Blackmagic devices are well formed", "[render][bmd]")
{
    seventhslide::test::ensure_qt_application();

    // With a driver but no card this is empty and the loop does not run.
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

TEST_CASE("a Blackmagic output is fed at its mode's own frame rate", "[render][bmd]")
{
    BmdDisplayModeInfo p30{.frame_duration = 1001, .time_scale = 30000};
    REQUIRE(p30.fps() > 29.9);
    REQUIRE(p30.fps() < 30.0);
    REQUIRE(p30.tick_interval() == seventhslide::render::frame_period(29.97));

    BmdDisplayModeInfo p25{.frame_duration = 1, .time_scale = 25};
    REQUIRE(p25.fps() == 25.0);
    // The OffscreenSink base assumes ~30 fps; a 25 fps mode must not inherit it.
    REQUIRE(p25.tick_interval() == 40ms);

    BmdDisplayModeInfo p60{.frame_duration = 1000, .time_scale = 60000};
    REQUIRE(p60.tick_interval() == seventhslide::render::frame_period(60));

    BmdDisplayModeInfo p5994{.frame_duration = 1001, .time_scale = 60000};
    REQUIRE(p5994.tick_interval() == seventhslide::render::frame_period(59.94));

    // A driver that reports nothing usable must not divide by zero.
    BmdDisplayModeInfo unknown;
    REQUIRE(unknown.fps() == 0.0);
    REQUIRE(unknown.tick_interval()
            == seventhslide::render::frame_period(seventhslide::render::k_default_frame_rate));
}
