#include "startup_check.hpp"

#include <QList>
#include <QMessageLogContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWindow>

#include <iostream>
#include <mutex>
#include <string_view>

namespace seventhslide::app {
namespace {

// Qt's critical messages while they are kept, from whichever thread said
// them; a check reads them when it finishes. The handler Qt had before is
// called outside the lock, so a message it writes cannot wait on this one.
std::mutex g_messages_mutex;
bool g_keeping = false;
QStringList g_critical_messages;
QtMessageHandler g_previous_handler = nullptr;

void keep_message(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    QtMessageHandler previous = nullptr;
    {
        const std::lock_guard lock(g_messages_mutex);
        // A fatal one ends the program here, before any check reads it.
        if (type == QtCriticalMsg) {
            g_critical_messages.append(message);
        }
        previous = g_previous_handler;
    }
    if (previous != nullptr) {
        previous(type, context, message);
    }
}

[[nodiscard]] QStringList kept_messages()
{
    const std::lock_guard lock(g_messages_mutex);
    return g_critical_messages;
}

}  // namespace

bool asks_for_startup_check(int argc, const char* const* argv)
{
    return argc == 2 && std::string_view{argv[1]} == "--startup-check";
}

void keep_critical_messages()
{
    // Under the lock, so a message on another thread waits for the handler
    // it passes on to.
    const std::lock_guard lock(g_messages_mutex);
    if (g_keeping) {
        return;
    }
    g_keeping = true;
    g_previous_handler = qInstallMessageHandler(keep_message);
}

void stop_keeping_critical_messages()
{
    const std::lock_guard lock(g_messages_mutex);
    if (!g_keeping) {
        return;
    }
    qInstallMessageHandler(g_previous_handler);
    g_previous_handler = nullptr;
    g_keeping = false;
    g_critical_messages.clear();
}

StartupCheck::StartupCheck(std::chrono::milliseconds deadline,
                           std::chrono::milliseconds settle,
                           QObject* parent)
    : QObject(parent)
    , deadline_(deadline)
    , settle_(settle)
{
    timer_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, [this] {
        add_problem(QStringLiteral("The window drew nothing in %1 seconds")
                        .arg(std::chrono::duration<double>(deadline_).count()));
        finish();
    });
    timer_.start(deadline_);
    settling_.setSingleShot(true);
    connect(&settling_, &QTimer::timeout, this, &StartupCheck::finish);
}

void StartupCheck::add_problem(const QString& problem)
{
    if (!done_) {
        problems_.append(problem);
    }
}

void StartupCheck::watch_engine(QQmlEngine& engine)
{
    connect(&engine, &QQmlEngine::warnings, this, [this](const QList<QQmlError>& errors) {
        for (const QQmlError& e : errors) {
            add_problem(QStringLiteral("QML: ") + e.toString());
        }
    });
}

void StartupCheck::watch_window(QQuickWindow& window)
{
    connect(&window, &QQuickWindow::frameSwapped, this, &StartupCheck::drew,
            Qt::SingleShotConnection);
    // Connected, so Qt leaves it to us rather than showing it and stopping.
    connect(&window, &QQuickWindow::sceneGraphError, this,
            [this](QQuickWindow::SceneGraphError, const QString& message) {
                add_problem(QStringLiteral("The window cannot draw: ") + message);
                finish();
            });
}

void StartupCheck::drew()
{
    timer_.stop();
    if (!done_ && !settling_.isActive()) {
        settling_.start(settle_);
    }
}

void StartupCheck::finish()
{
    if (done_) {
        return;
    }
    done_ = true;
    timer_.stop();
    settling_.stop();
    for (const QString& message : kept_messages()) {
        problems_.append(QStringLiteral("Qt: ") + message);
    }
    for (const QString& problem : problems_) {
        std::cerr << "Startup check: " << problem.toStdString() << '\n';
    }
    std::cerr << std::flush;
    if (problems_.isEmpty()) {
        std::cout << "Startup check: the window opened and drew its first frame\n" << std::flush;
    }
    emit finished(problems_.isEmpty() ? 0 : 1);
}

}  // namespace seventhslide::app
