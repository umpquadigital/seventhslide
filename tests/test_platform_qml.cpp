// Platform (QML): what the interface writes the system's own way.

#include "platform_qml.hpp"

#include <catch2/catch_test_macros.hpp>

using seventhslide::app::PlatformQml;

TEST_CASE("Platform writes a shortcut as the system does", "[app][platform]")
{
    const PlatformQml platform;
#if defined(Q_OS_MACOS)
    // Ctrl is Command there, shown as its sign.
    CHECK(platform.shortcutText(QStringLiteral("Ctrl+Shift+G")).contains(QChar(0x2318)));
#else
    CHECK(platform.shortcutText(QStringLiteral("Ctrl+Shift+G")) == QStringLiteral("Ctrl+Shift+G"));
    CHECK(platform.shortcutText(QStringLiteral("Ctrl+]")) == QStringLiteral("Ctrl+]"));
#endif
}
