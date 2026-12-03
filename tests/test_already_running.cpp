// A second copy of SeventhSlide waiting for the one that has the data folder
// (already_running.hpp): what ends the wait, and with what.

#include <catch2/catch_test_macros.hpp>

#include "already_running.hpp"
#include "test_qt_app.hpp"
#include "test_wait.hpp"
#include "ui_test_helpers.hpp"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QTimer>

#include <chrono>
#include <functional>

using seventhslide::app::OtherCopy;
using seventhslide::app::wait_for_other_copy;
using Got = seventhslide::util::FileLock::Got;
using std::chrono::hours;
using std::chrono::milliseconds;

namespace {

/// The window that says SeventhSlide is already running; null while it is not
/// shown.
QQuickWindow* shown_window()
{
    for (auto* window : QGuiApplication::topLevelWindows()) {
        auto* quick = qobject_cast<QQuickWindow*>(window);
        if (quick != nullptr && quick->isVisible() && quick->property("openAnyway").isValid()) {
            return quick;
        }
    }
    return nullptr;
}

/// What the QML engine warned of since ``wait_and`` began.
QStringList g_warnings;

/// Wait behind a copy that stays, with the window shown at once, and do
/// ``act`` with it once it is. Nothing is warned of meanwhile.
OtherCopy wait_and(const std::function<void(QQuickWindow&)>& act)
{
    seventhslide::test::ensure_qt_application();
    QTimer look;
    QObject::connect(&look, &QTimer::timeout, [&] {
        auto* window = shown_window();
        if (window != nullptr) {
            look.stop();
            act(*window);
        }
    });
    look.start(5);
    // What ``act`` does ends the wait; should it not, this does.
    QTimer failsafe;
    failsafe.setSingleShot(true);
    QObject::connect(&failsafe, &QTimer::timeout, [] {
        FAIL_CHECK("the wait did not end");
        if (auto* window = shown_window()) {
            window->close();
        }
    });
    failsafe.start(std::chrono::seconds(20));
    g_warnings.clear();
    const auto before = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext&, const QString& text) {
        if (type != QtDebugMsg && type != QtInfoMsg && text.contains(QStringLiteral(".qml"))) {
            g_warnings.append(text);
        }
    });
    const auto came = wait_for_other_copy([] { return Got::Held; }, milliseconds(0), milliseconds(5));
    qInstallMessageHandler(before);
    CHECK(g_warnings.join(u'\n').toStdString().empty());
    CHECK_FALSE(look.isActive());
    CHECK(shown_window() == nullptr);
    CHECK(QGuiApplication::quitOnLastWindowClosed());
    return came;
}

void press(QQuickWindow& window, const QString& name)
{
    auto* button = seventhslide::test::visible_button_under(window.contentItem(), name);
    if (button == nullptr) {
        FAIL_CHECK("no button " << name.toStdString());
        window.close();  // or the wait would not end
        return;
    }
    seventhslide::test::click(&window, seventhslide::test::centre_of(button));
}

}  // namespace

TEST_CASE("A copy that goes while a second starts is followed with nothing shown", "[already_running]")
{
    seventhslide::test::ensure_qt_application();
    int tries = 0;
    bool shown = false;
    const auto came = wait_for_other_copy(
        [&] {
            shown = shown || shown_window() != nullptr;
            return ++tries > 1 ? Got::Taken : Got::Held;
        },
        hours(1), milliseconds(5));
    CHECK(came == OtherCopy::Gone);
    CHECK(tries == 2);
    CHECK_FALSE(shown);
}

TEST_CASE("The window that says SeventhSlide is already running goes on by itself once the other copy has gone",
          "[already_running]")
{
    seventhslide::test::ensure_qt_application();
    bool shown = false;
    const auto came = wait_for_other_copy(
        [&] {
            shown = shown || shown_window() != nullptr;
            return shown ? Got::Taken : Got::Held;
        },
        milliseconds(0), milliseconds(5));
    CHECK(came == OtherCopy::Gone);
    CHECK(shown);
    CHECK(shown_window() == nullptr);
}

TEST_CASE("Waiting for a copy known to be there, a try that fails is not its going", "[already_running]")
{
    seventhslide::test::ensure_qt_application();
    int tries = 0;
    const auto came = wait_for_other_copy([&] { return ++tries > 3 ? Got::Taken : Got::Failed; }, hours(1),
                                          milliseconds(5));
    CHECK(came == OtherCopy::Gone);
    CHECK(tries == 4);
}

TEST_CASE("A second copy opens anyway when asked to, and not when its window is closed", "[already_running]")
{
    CHECK(wait_and([](QQuickWindow& window) { press(window, QStringLiteral("openAnyway")); })
          == OtherCopy::OpenAnyway);
    CHECK(wait_and([](QQuickWindow& window) { press(window, QStringLiteral("close")); }) == OtherCopy::Leave);
    CHECK(wait_and([](QQuickWindow& window) { window.close(); }) == OtherCopy::Leave);
}

TEST_CASE("A second copy told to quit as it waits does not open", "[already_running]")
{
    CHECK(wait_and([](QQuickWindow&) { QCoreApplication::exit(0); }) == OtherCopy::Leave);
    // The application is quitting until an exec() of its own has ended: so
    // that tests after this one can run event loops.
    QTimer::singleShot(0, qApp, [] { QCoreApplication::exit(0); });
    QCoreApplication::exec();
}

TEST_CASE("A copy opened beside another takes the lock once it is free, and keeps it", "[already_running]")
{
    seventhslide::test::ensure_qt_application();
    QObject parent;
    int tries = 0;
    seventhslide::app::keep_taking(
        [&] {
            ++tries;
            return tries == 1 ? Got::Held : tries == 2 ? Got::Failed : Got::Taken;
        },
        &parent, milliseconds(1));
    auto* timer = parent.findChild<QTimer*>();
    REQUIRE(timer != nullptr);
    REQUIRE(seventhslide::test::wait_until([&] { return !timer->isActive(); }));
    CHECK(tries == 3);
}
