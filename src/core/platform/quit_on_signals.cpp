#include "seventhslide/platform/quit_on_signals.hpp"

#include <QCoreApplication>
#include <QtGlobal>

#ifdef Q_OS_WIN
#include <QAbstractNativeEventFilter>
#include <QByteArray>

#include <windows.h>
#else
#include <QSocketNotifier>

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace seventhslide::platform {
namespace {

#ifdef Q_OS_WIN

/// On a thread Windows makes for it. After any event but Ctrl+C and Ctrl+Break
/// Windows ends the process as soon as this returns, so it doesn't: the
/// program's own end takes this thread with it.
BOOL WINAPI on_console_event(DWORD event)
{
    QMetaObject::invokeMethod(QCoreApplication::instance(), &QCoreApplication::quit, Qt::QueuedConnection);
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) {
        Sleep(INFINITE);
    }
    return TRUE;
}

/// WM_CLOSE to the thread, not to a window: QProcess::terminate()'s polite
/// stop, the same as SIGTERM elsewhere.
class QuitOnClose final : public QAbstractNativeEventFilter
{
public:
    bool nativeEventFilter(const QByteArray& type, void* message, qintptr* /*result*/) override
    {
        const auto* msg = static_cast<const MSG*>(message);
        if (type == "windows_generic_MSG" && msg->message == WM_CLOSE && msg->hwnd == nullptr) {
            QCoreApplication::quit();
            return true;
        }
        return false;
    }
};

#else

/// A signal handler may only write; the event loop reads the other end.
int g_signal_pipe[2] = {-1, -1};

void on_signal(int)
{
    // What the signal interrupted may be about to read errno.
    const int before = errno;
    const char one = 1;
    if (::write(g_signal_pipe[0], &one, 1) < 0) {
        // Full: a quit is on its way already.
    }
    errno = before;
}

#endif

}  // namespace

void quit_on_signals()
{
#ifdef Q_OS_WIN
    SetConsoleCtrlHandler(on_console_event, TRUE);
    static QuitOnClose quit_on_close;
    QCoreApplication::instance()->installNativeEventFilter(&quit_on_close);
#else
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, g_signal_pipe) != 0) {
        return;
    }
    for (const int fd : g_signal_pipe) {
        ::fcntl(fd, F_SETFD, FD_CLOEXEC);
        ::fcntl(fd, F_SETFL, O_NONBLOCK);
    }
    auto* notifier = new QSocketNotifier(g_signal_pipe[1], QSocketNotifier::Read, QCoreApplication::instance());
    QObject::connect(notifier, &QSocketNotifier::activated, notifier, [] {
        char got[64];
        bool told = false;
        while (::read(g_signal_pipe[1], got, sizeof got) > 0) {
            told = true;
        }
        if (told) {
            QCoreApplication::quit();
        }
    });
    struct sigaction action {};
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    for (const int signal : {SIGTERM, SIGINT, SIGHUP}) {
        struct sigaction before {};
        if (sigaction(signal, nullptr, &before) == 0 && before.sa_handler == SIG_IGN) {
            continue;
        }
        sigaction(signal, &action, nullptr);
    }
#endif
}

}  // namespace seventhslide::platform
