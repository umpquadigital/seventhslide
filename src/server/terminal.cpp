#include "terminal.hpp"

#include <QtGlobal>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <iostream>
#include <stdexcept>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <csignal>
#include <termios.h>
#include <unistd.h>
#endif

namespace seventhslide::server {
namespace {

std::string next_line()
{
    std::string line;
    if (!std::getline(std::cin, line) && line.empty()) {
        throw std::runtime_error("Nothing was typed.");
    }
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    return line;
}

#ifdef Q_OS_WIN

/// The console's mode as it was, while a secret is typed.
std::atomic<DWORD> g_echoing{0};

/// Ctrl-C, or the console closed: the console is the command prompt's, and
/// outlives the program. What the event does then is left to the system.
BOOL WINAPI echo_again(DWORD)
{
    SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), g_echoing);
    return FALSE;
}

/// What is typed is not shown, until this is gone or the program ends.
class EchoOff {
public:
    EchoOff()
    {
        DWORD mode = 0;
        on_ = GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) != 0;
        if (on_) {
            g_echoing = mode;
            SetConsoleCtrlHandler(echo_again, TRUE);
            SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), mode & ~static_cast<DWORD>(ENABLE_ECHO_INPUT));
        }
    }
    ~EchoOff()
    {
        if (on_) {
            SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), g_echoing);
            SetConsoleCtrlHandler(echo_again, FALSE);
        }
    }
    EchoOff(const EchoOff&) = delete;
    EchoOff& operator=(const EchoOff&) = delete;
    /// Whether there is a console to hide it on.
    [[nodiscard]] bool on() const noexcept { return on_; }

private:
    bool on_ = false;
};

#else

/// What ends the program, from the terminal or not.
constexpr std::array k_ending{SIGINT, SIGQUIT, SIGTERM, SIGHUP};

/// The terminal as it was, while a secret is typed: set before, and left
/// alone while, ``echo_again`` may run.
termios g_echoing{};

/// The terminal as it was, then what the signal does by default
/// (``SA_RESETHAND``): the terminal is the shell's, and outlives the program.
/// Only what a signal handler may call. Not from the background, where the
/// terminal is another program's by now.
void echo_again(int signal)
{
    if (tcgetpgrp(STDIN_FILENO) == getpgrp()) {
        tcsetattr(STDIN_FILENO, TCSANOW, &g_echoing);
    }
    raise(signal);
}

/// What is typed is not shown, until this is gone or the program ends.
class EchoOff {
public:
    EchoOff()
    {
        on_ = isatty(STDIN_FILENO) != 0 && tcgetattr(STDIN_FILENO, &g_echoing) == 0;
        if (!on_) {
            return;
        }
        struct sigaction action {};
        action.sa_handler = echo_again;
        sigemptyset(&action.sa_mask);
        action.sa_flags = SA_RESETHAND;
        for (std::size_t i = 0; i < k_ending.size(); ++i) {
            // One ignored stays so.
            sigaction(k_ending.at(i), nullptr, &before_.at(i));
            if (before_.at(i).sa_handler != SIG_IGN) {
                sigaction(k_ending.at(i), &action, nullptr);
            }
        }
        termios quiet = g_echoing;
        quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet);
    }
    ~EchoOff()
    {
        if (!on_) {
            return;
        }
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_echoing);
        for (std::size_t i = 0; i < k_ending.size(); ++i) {
            sigaction(k_ending.at(i), &before_.at(i), nullptr);
        }
    }
    EchoOff(const EchoOff&) = delete;
    EchoOff& operator=(const EchoOff&) = delete;
    /// Whether there is a terminal to hide it on.
    [[nodiscard]] bool on() const noexcept { return on_; }

private:
    bool on_ = false;
    /// What each of ``k_ending`` did.
    std::array<struct sigaction, k_ending.size()> before_{};
};

#endif

}  // namespace

std::string read_secret(std::string_view prompt)
{
    std::cerr << prompt << std::flush;
    const EchoOff echo_off;
    auto line = next_line();
    if (echo_off.on()) {
        std::cerr << '\n';
    }
    return line;
}

std::string read_line(std::string_view prompt)
{
    std::cerr << prompt << std::flush;
    return next_line();
}

bool confirm(std::string_view prompt)
{
    try {
        return read_line(prompt) == "yes";
    } catch (const std::runtime_error&) {
        return false;
    }
}

bool has_terminal()
{
#ifdef Q_OS_WIN
    DWORD mode = 0;
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) != 0
           && GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) != 0;
#else
    return isatty(STDIN_FILENO) != 0 && isatty(STDOUT_FILENO) != 0;
#endif
}

#ifdef Q_OS_WIN
namespace {

/// The console's code pages as UTF-8 while the program runs, and as they
/// were again after: the console is the command prompt's, and outlives it.
void use_utf8_console()
{
    struct Restore {
        UINT input = GetConsoleCP();
        UINT output = GetConsoleOutputCP();
        ~Restore()
        {
            if (input != 0) {
                SetConsoleCP(input);
            }
            if (output != 0) {
                SetConsoleOutputCP(output);
            }
        }
    };
    static Restore restore;
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);
}

}  // namespace
#endif

void use_parent_console()
{
#ifdef Q_OS_WIN
    // Output already going somewhere (a file, a pipe, the console of
    // seventhslide-server.exe) stays there.
    if (GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) == FILE_TYPE_UNKNOWN
        && AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* stream = nullptr;
        freopen_s(&stream, "CONOUT$", "w", stdout);
        freopen_s(&stream, "CONOUT$", "w", stderr);
        freopen_s(&stream, "CONIN$", "r", stdin);
        std::ios::sync_with_stdio();
    }
    // No console (a service, Task Scheduler): GetConsoleCP says 0, and
    // nothing is changed.
    if (GetConsoleCP() != 0) {
        use_utf8_console();
    }
#endif
}

}  // namespace seventhslide::server
