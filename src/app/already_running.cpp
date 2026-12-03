#include "already_running.hpp"

#include "icon_image_provider.hpp"

#include <QCoreApplication>
#include <QEventLoop>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QTimer>

#include <iostream>
#include <memory>
#include <utility>

namespace seventhslide::app {

OtherCopy wait_for_other_copy(const TakeLock& take, std::chrono::milliseconds quiet,
                              std::chrono::milliseconds retry)
{
    // What came of it is kept here, not in the loop's result: a quit ends
    // every loop, with the result it likes.
    auto came = OtherCopy::Leave;
    // Closing the window is not the end of the app.
    const auto as_it_was = qScopeGuard(
        [was = QGuiApplication::quitOnLastWindowClosed()] { QGuiApplication::setQuitOnLastWindowClosed(was); });
    QGuiApplication::setQuitOnLastWindowClosed(false);

    QEventLoop loop;
    std::unique_ptr<QQmlApplicationEngine> engine;
    QTimer tries;
    QObject::connect(&tries, &QTimer::timeout, &loop, [&] {
        if (take() == util::FileLock::Got::Taken) {
            came = OtherCopy::Gone;
            loop.quit();
        }
    });
    tries.start(retry);
    QTimer::singleShot(quiet, &loop, [&] {
        std::cerr << "SeventhSlide is already running with this data folder\n";
        engine = std::make_unique<QQmlApplicationEngine>();
        engine->addImageProvider(QStringLiteral("ssicon"), new IconImageProvider());
        engine->loadFromModule("SeventhSlide", "AlreadyRunning");
        auto* window = engine->rootObjects().isEmpty() ? nullptr
                                                       : qobject_cast<QQuickWindow*>(engine->rootObjects().first());
        if (window == nullptr) {
            loop.quit();
            return;
        }
        QObject::connect(window, &QQuickWindow::closing, &loop, [&, window] {
            // Not when a try in the same turn took the lock.
            if (came == OtherCopy::Leave && window->property("openAnyway").toBool()) {
                came = OtherCopy::OpenAnyway;
            }
            loop.quit();
        });
        window->requestActivate();
    });
    (void)loop.exec();
    return came;
}

void keep_taking(TakeLock take, QObject* parent, std::chrono::milliseconds every)
{
    auto* tries = new QTimer(parent);
    QObject::connect(tries, &QTimer::timeout, tries, [take = std::move(take), tries] {
        if (take() == util::FileLock::Got::Taken) {
            tries->stop();
        }
    });
    tries->start(every);
}

QString opened_beside_another()
{
    return QCoreApplication::translate(
        "AlreadyRunning",
        "This copy of SeventhSlide was opened while another was running, so libraries cannot be added, renamed or "
        "removed in it, and changes to this computer's settings last only until it is closed. Close both copies, "
        "then open SeventhSlide again.");
}

}  // namespace seventhslide::app
