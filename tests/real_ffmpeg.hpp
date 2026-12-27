#pragma once

// The tools installed here, for the tests that run them: one run to its end,
// what a command's arguments hold, and what the ffmpeg can do.

#include <catch2/catch_test_macros.hpp>

#include <QProcess>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::test {

/// Runs ``program`` with ``args``: whether it ended well. ``out`` takes what it
/// printed; how it ended and what it said of errors show when the caller's next
/// check fails.
[[nodiscard]] inline bool run_tool(const std::filesystem::path& program,
                                   const std::vector<std::string>& args, std::string* out = nullptr)
{
    INFO(program.string());
    QStringList list;
    for (const auto& a : args) {
        list << QString::fromStdString(a);
    }
    QProcess p;
    p.start(QString::fromStdString(program.string()), list);
    REQUIRE(p.waitForFinished(120000));
    if (out != nullptr) {
        *out = p.readAllStandardOutput().toStdString();
    }
    const bool crashed = p.exitStatus() != QProcess::NormalExit;
    UNSCOPED_INFO(program.string() << (crashed ? " crashed, " : " ended, ") << p.exitCode() << ": "
                                   << p.readAllStandardError().toStdString());
    return !crashed && p.exitCode() == 0;
}

[[nodiscard]] inline bool has(const std::vector<std::string>& args, std::string_view a)
{
    return std::ranges::find(args, a) != args.end();
}

/// ``args`` holds ``a`` with ``b`` just after it.
[[nodiscard]] inline bool has(const std::vector<std::string>& args, std::string_view a,
                              std::string_view b)
{
    return !std::ranges::search(args, std::array{a, b}).empty();
}

/// ``ffmpeg`` has the encoder ``name``, by its own list: builds differ
/// (Fedora's has no libx264).
[[nodiscard]] inline bool ffmpeg_has_encoder(const std::filesystem::path& ffmpeg,
                                             std::string_view name)
{
    // One that does not list them is broken, not without the encoder.
    std::string listed;
    REQUIRE(run_tool(ffmpeg, {"-hide_banner", "-encoders"}, &listed));
    // Each line: flags, name, what it is (which may name another).
    const auto lines = QString::fromStdString(listed).split(QLatin1Char('\n'));
    for (const QString& line : lines) {
        if (line.simplified().section(QLatin1Char(' '), 1, 1) == QString::fromUtf8(name)) {
            return true;
        }
    }
    return false;
}

} // namespace seventhslide::test
