// seventhslide --startup-check (startup_check.hpp): what finishes it, and
// with which code.

#include <catch2/catch_test_macros.hpp>

#include "startup_check.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/util/file_lock.hpp>

#include <QEventLoop>
#include <QProcess>
#include <QProcessEnvironment>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QTimer>

#include <chrono>
#include <filesystem>
#include <iterator>
#include <memory>
#include <string>

using seventhslide::app::StartupCheck;

namespace {

/// The code ``check`` finishes with, from an event loop of its own; -1 if it
/// has not finished in ``limit``.
int code_of(StartupCheck& check, std::chrono::milliseconds limit = std::chrono::seconds(20))
{
    QEventLoop loop;
    QObject::connect(&check, &StartupCheck::finished, &loop,
                     [&loop](int code) { loop.exit(code); });
    QTimer::singleShot(limit, &loop, [&loop] { loop.exit(-1); });
    return loop.exec();
}

}  // namespace

TEST_CASE("Only --startup-check, alone, asks for the startup check", "[startup_check]")
{
    using seventhslide::app::asks_for_startup_check;
    const char* alone[] = {"seventhslide", "--startup-check"};
    const char* none[] = {"seventhslide"};
    const char* more[] = {"seventhslide", "--startup-check", "x"};
    const char* server[] = {"seventhslide", "--server"};
    CHECK(asks_for_startup_check(2, alone));
    CHECK_FALSE(asks_for_startup_check(1, none));
    CHECK_FALSE(asks_for_startup_check(3, more));
    CHECK_FALSE(asks_for_startup_check(2, server));
}

TEST_CASE("The startup check passes on the window's first frame", "[startup_check]")
{
    seventhslide::test::ensure_qt_application();
    StartupCheck check(std::chrono::seconds(20), std::chrono::milliseconds(50));
    QQuickWindow window;
    window.resize(200, 100);
    check.watch_window(window);
    window.show();
    CHECK(code_of(check) == 0);
    CHECK(check.problems().isEmpty());
}

TEST_CASE("A problem before the first frame fails the startup check", "[startup_check]")
{
    seventhslide::test::ensure_qt_application();
    StartupCheck check(std::chrono::seconds(20), std::chrono::milliseconds(50));
    check.add_problem(QStringLiteral("Qt has no OpenSSL TLS backend"));
    QQuickWindow window;
    window.resize(200, 100);
    check.watch_window(window);
    window.show();
    CHECK(code_of(check) == 1);
    CHECK(check.problems() == QStringList{QStringLiteral("Qt has no OpenSSL TLS backend")});
}

TEST_CASE("A QML warning fails the startup check", "[startup_check]")
{
    seventhslide::test::ensure_qt_application();
    StartupCheck check(std::chrono::seconds(20), std::chrono::milliseconds(50));
    QQmlEngine engine;
    check.watch_engine(engine);
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nItem { width: undefined_name }\n", QUrl());
    std::unique_ptr<QObject> item(component.create());
    REQUIRE(item != nullptr);
    QQuickWindow window;
    window.resize(200, 100);
    check.watch_window(window);
    window.show();
    CHECK(code_of(check) == 1);
    REQUIRE(check.problems().size() == 1);
    CHECK(check.problems().front().startsWith(QStringLiteral("QML: ")));
}

TEST_CASE("A critical message from Qt fails the startup check", "[startup_check]")
{
    seventhslide::test::ensure_qt_application();
    StartupCheck check(std::chrono::seconds(20), std::chrono::milliseconds(50));
    seventhslide::app::keep_critical_messages();
    qCritical("No platform plugin");
    qWarning("Only a warning");
    QQuickWindow window;
    window.resize(200, 100);
    check.watch_window(window);
    window.show();
    const int code = code_of(check);
    seventhslide::app::stop_keeping_critical_messages();
    CHECK(code == 1);
    CHECK(check.problems() == QStringList{QStringLiteral("Qt: No platform plugin")});
}

TEST_CASE("A QML warning after the first frame, as it settles, fails the startup check",
          "[startup_check]")
{
    seventhslide::test::ensure_qt_application();
    StartupCheck check(std::chrono::seconds(20), std::chrono::seconds(2));
    QQmlEngine engine;
    check.watch_engine(engine);
    QQuickWindow window;
    window.resize(200, 100);
    check.watch_window(window);
    // Made once the window has drawn, as an asynchronous Loader's item is.
    std::unique_ptr<QObject> item;
    QObject::connect(&window, &QQuickWindow::frameSwapped, &engine, [&engine, &item] {
        if (item) {
            return;
        }
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nItem { width: undefined_name }\n", QUrl());
        item.reset(component.create());
    }, Qt::QueuedConnection);
    window.show();
    CHECK(code_of(check) == 1);
    REQUIRE(check.problems().size() == 1);
    CHECK(check.problems().front().startsWith(QStringLiteral("QML: ")));
}

TEST_CASE("A window that draws nothing by the deadline fails the startup check", "[startup_check]")
{
    seventhslide::test::ensure_qt_application();
    StartupCheck check(std::chrono::milliseconds(50), std::chrono::milliseconds(50));
    QQuickWindow window;
    check.watch_window(window);  // never shown
    CHECK(code_of(check) == 1);
    REQUIRE(check.problems().size() == 1);
    CHECK(check.problems().front().startsWith(QStringLiteral("The window drew nothing")));
}

TEST_CASE("The program does not start beside the copy that has its data folder", "[startup_check]")
{
#ifndef SEVENTHSLIDE_APP_PROGRAM
    SKIP("The program is not built here");
#else
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    const auto folder = [&](const char* name) { return QString::fromStdString((tmp.path / name).string()); };
    std::filesystem::create_directories(tmp.path / "data");
    // The running copy's.
    seventhslide::util::FileLock lock;
    REQUIRE(lock.take(tmp.path / "data" / "app.lock") == seventhslide::util::FileLock::Got::Taken);

    auto env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    env.insert(QStringLiteral("SEVENTHSLIDE_DATA_DIR"), folder("data"));
    env.insert(QStringLiteral("SEVENTHSLIDE_SETTINGS_DIR"), folder("settings"));
    QProcess program;
    program.setProcessEnvironment(env);
    program.start(QStringLiteral(SEVENTHSLIDE_APP_PROGRAM), {QStringLiteral("--startup-check")});
    REQUIRE(program.waitForFinished(120000));
    const auto said = program.readAllStandardError().toStdString();
    INFO(said);
    CHECK(program.exitStatus() == QProcess::NormalExit);
    CHECK(program.exitCode() == 1);
    CHECK(said.find("SeventhSlide is already running with this data folder") != std::string::npos);
    // It left the folder as it was.
    CHECK(std::distance(std::filesystem::directory_iterator(tmp.path / "data"), {}) == 1);
#endif
}
