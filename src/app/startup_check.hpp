#pragma once

// ``seventhslide --startup-check``: the program starts as it does for the
// operator, waits for the operator window to draw its first frame and a few
// seconds more (what loads after it), and quits: 0 when it drew one and
// nothing went wrong, 1 with each thing that did on stderr. CI starts the
// Windows program so from the folder it is gathered in, and the release
// workflow again from where it is installed (packaging/windows/check.ps1,
// docs/BUILDING.md, "CI"), and the Ubuntu 24.04 deb, which carries its own
// Qt, once installed: a QML module, a plugin or a DLL left out of the
// package shows there, which ``--server help`` never loads.

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <chrono>

class QQmlEngine;
class QQuickWindow;

namespace seventhslide::app {

/// Whether the program was asked for the startup check: ``--startup-check``
/// as its only argument.
[[nodiscard]] bool asks_for_startup_check(int argc, const char* const* argv);

/// From now, Qt's critical messages, from any thread, are kept for the
/// startup check; every message still goes where it went. Before the
/// application object, so its own are kept too. Once is enough.
void keep_critical_messages();
/// No longer, and those kept are dropped (for tests).
void stop_keeping_critical_messages();

class StartupCheck : public QObject {
    Q_OBJECT
public:
    /// ``deadline``: how long the program has, from now, for the window's
    /// first frame. ``settle``: how long it goes on after that, for what
    /// loads once the window is up (an asynchronous Loader, an image).
    explicit StartupCheck(std::chrono::milliseconds deadline,
                          std::chrono::milliseconds settle = std::chrono::seconds(3),
                          QObject* parent = nullptr);

    /// Something that went wrong while the program started.
    void add_problem(const QString& problem);
    /// What the engine warns of (a binding that fails, a module not found)
    /// is a problem.
    void watch_engine(QQmlEngine& engine);
    /// The window's first frame finishes the check, once it has settled. A
    /// scene graph that fails (no graphics) is a problem, as is no frame by
    /// the deadline (no window watched included), and either finishes it at
    /// once.
    void watch_window(QQuickWindow& window);
    /// Prints each problem, with the critical messages kept
    /// (``keep_critical_messages``), and says ``finished``, once; nothing
    /// after.
    void finish();

    // ---- For tests ----------------------------------------------------
    /// The problems found so far.
    [[nodiscard]] const QStringList& problems() const { return problems_; }

signals:
    /// Once: 0 with no problem, 1 otherwise. Each problem is on stderr by
    /// then.
    void finished(int code);

private:
    void drew();

    std::chrono::milliseconds deadline_;
    std::chrono::milliseconds settle_;
    QTimer timer_;
    QTimer settling_;
    QStringList problems_;
    bool done_ = false;
};

}  // namespace seventhslide::app
