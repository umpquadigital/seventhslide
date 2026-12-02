#pragma once

// What the ffmpeg installed here can do, for the tests that run it.

#include <catch2/catch_test_macros.hpp>

#include <QProcess>
#include <QString>

#include <filesystem>
#include <string_view>

namespace seventhslide::test {

/// ``ffmpeg`` has the encoder ``name``, by its own list: builds differ
/// (Fedora's has no libx264).
[[nodiscard]] inline bool ffmpeg_has_encoder(const std::filesystem::path& ffmpeg,
                                             std::string_view name)
{
    QProcess list;
    list.start(QString::fromStdString(ffmpeg.string()),
               {QStringLiteral("-hide_banner"), QStringLiteral("-encoders")});
    // One that does not list them is broken, not without the encoder.
    REQUIRE(list.waitForFinished(30000));
    REQUIRE(list.exitStatus() == QProcess::NormalExit);
    REQUIRE(list.exitCode() == 0);
    // Each line: flags, name, what it is (which may name another).
    const auto lines = QString::fromUtf8(list.readAllStandardOutput()).split(QLatin1Char('\n'));
    for (const QString& line : lines) {
        if (line.simplified().section(QLatin1Char(' '), 1, 1) == QString::fromUtf8(name)) {
            return true;
        }
    }
    return false;
}

} // namespace seventhslide::test
