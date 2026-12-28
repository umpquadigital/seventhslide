#pragma once

// Shared Qt application bootstrap for Catch2 tests.
// Prefer QGuiApplication so layout font metrics work in-process
// alongside Qt Sql tests. Idempotent across translation units.

#include <QCoreApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QSettings>
#include <QTemporaryDir>

#include <cstdlib>

namespace seventhslide::test {

/// The app's interface font and controls' style, and its QML engine's way of
/// collecting garbage; only in a program with the app (qt_app_look.cpp).
void use_app_look();
/// A program with the app: work marked never to run on the window's thread
/// (off_gui.hpp) fails the test that runs it there. ``use_app_look`` does it.
void fail_work_marked_off_gui();

/// Start the application, unless it runs. In a program with
/// test_qt_listener.cpp it runs before each test begins; in the others (core,
/// sync, syncapp and bmd_driver) a test that needs it calls this.
inline void ensure_qt_application()
{
    if (QGuiApplication::instance() != nullptr) {
        return;
    }
    // Headless CI / no DISPLAY: offscreen platform plugin. A run of the real
    // web-page renderer's test (test_webengine.cpp) needs the GPU, so the
    // display's own platform.
    if (!qEnvironmentVariableIsSet("SEVENTHSLIDE_TEST_WEBENGINE")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    // Settings go to a directory of this process, so no run reads another's and
    // none reads or writes the user's own. As INI files: no path redirects the
    // registry or macOS's preferences.
    static QTemporaryDir settings_dir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_dir.path());
    static int argc = 1;
    static char arg0[] = "seventhslide_tests";
    static char* argv[] = {arg0, nullptr};
    new QGuiApplication(argc, argv);
#ifdef SEVENTHSLIDE_TESTS_HAVE_APP
    use_app_look();
#endif
}

/// In a program without test_qt_listener.cpp, the first base or member of a
/// fixture whose other members need the application: they are constructed
/// before the fixture's own constructor runs.
struct QtBootstrap {
    QtBootstrap() { ensure_qt_application(); }
};

/// Deliver every queued deleteLater now. The tests seldom run an event loop,
/// so without this a queued delete waits for whatever runs one next.
inline void flush_deferred_deletes()
{
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

}  // namespace seventhslide::test
