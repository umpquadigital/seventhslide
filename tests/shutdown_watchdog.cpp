// The watchdog over a test program's ending (shutdown_watchdog.hpp).
//
// It runs while the program's static objects are destroyed, and while any
// thread may be stuck holding a lock, so once armed it touches only what
// outlives them and takes as few locks as it can: its state is allocated once
// and never freed, it writes to stderr's file descriptor or handle (not
// through stdio), and it ends the program without running its teardown again
// (TerminateProcess, _Exit).

#include "shutdown_watchdog.hpp"

#include <QtGlobal>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstddef>
#include <cstdio>
#include <cstdlib>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <thread>
#endif

namespace seventhslide::test {

namespace {

/// The exit code of a program the watchdog ends, as timeout(1)'s.
constexpr int k_exit_code = 124;
constexpr int k_default_seconds = 60;
/// A day: more is taken as a day.
constexpr int k_longest_seconds = 24 * 60 * 60;

/// Text built in place, cut at its capacity: no allocation.
template <std::size_t N>
struct Text {
    char data[N];
    std::size_t size = 0;

    void add(const char* s)
    {
        for (; *s != '\0' && size < N; ++s) {
            data[size++] = *s;
        }
    }
    void add(char c)
    {
        if (size < N) {
            data[size++] = c;
        }
    }
    void add_decimal(int v)
    {
        char digits[12] = {};
        (void)std::to_chars(digits, digits + sizeof digits - 1, v);
        add(digits);
    }
};

void write_stderr(const char* data, std::size_t size)
{
#ifdef _WIN32
    const HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (err == nullptr || err == INVALID_HANDLE_VALUE) {
        return;
    }
    DWORD written = 0;
    WriteFile(err, data, static_cast<DWORD>(size), &written, nullptr);
#else
    while (size > 0) {
        const ssize_t n = ::write(STDERR_FILENO, data, size);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return;
        }
        data += n;
        size -= static_cast<std::size_t>(n);
    }
#endif
}

/// What the message says, set once when armed.
struct Watch {
    Text<1024> program;
    int seconds = k_default_seconds;
    int tests_result = 0;
};

Watch* g_watch = nullptr;
std::atomic<int> g_step{static_cast<int>(ShutdownStep::ClosingApplication)};

[[noreturn]] void fire()
{
    Text<2048> message;
    message.add("\nShutdown watchdog: ");
    if (g_watch->program.size == 0) {
        message.add("the test program");
    }
    for (std::size_t i = 0; i < g_watch->program.size; ++i) {
        message.add(g_watch->program.data[i]);
    }
    message.add(" did not end within ");
    message.add_decimal(g_watch->seconds);
    message.add(" s of its tests' end (");
    if (g_watch->tests_result == 0) {
        message.add("they passed");
    } else {
        message.add("Catch2 returned ");
        message.add_decimal(g_watch->tests_result);
    }
    message.add("). It was ");
    switch (static_cast<ShutdownStep>(g_step.load())) {
    case ShutdownStep::ClosingApplication:
        message.add("deleting the Qt application, which waits for Qt's thread pools, mpv's cores "
                    "and streams' encoder probes");
        break;
    case ShutdownStep::Exiting:
        message.add("returning from main(): destroying static objects, running exit handlers");
        break;
    }
    message.add(". It is ended with exit code ");
    message.add_decimal(k_exit_code);
    message.add(".\n");
    write_stderr(message.data, message.size);

#ifdef _WIN32
    // Not ExitProcess (nor _Exit, which calls it): that runs every DLL's
    // teardown, under the loader lock the main thread may hold.
    TerminateProcess(GetCurrentProcess(), k_exit_code);
#endif
    std::_Exit(k_exit_code);
}

#ifdef _WIN32
DWORD WINAPI watch_thread(LPVOID started)
{
    SetEvent(static_cast<HANDLE>(started));
    Sleep(static_cast<DWORD>(g_watch->seconds) * 1000);
    fire();
}

/// What the program ends with, once main() is returning it.
std::atomic<bool> g_ending{false};
std::atomic<int> g_result{0};

void end_program()
{
    if (!g_ending.load()) {
        return;  // exit() was called from elsewhere: it goes on as it would.
    }
    // What the C runtime would write out after this. The C++ streams hold
    // nothing back from it.
    (void)std::fflush(nullptr);
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(g_result.load()));
}

/// Registered before any static object of the program is made, so it runs
/// after the last of them is destroyed.
[[gnu::constructor(101)]] void end_program_last()
{
    (void)std::atexit(end_program);
}
#endif

}  // namespace

void arm_shutdown_watchdog(int argc, const char* const* argv, int tests_result)
{
    bool set = false;
    const int seconds = qEnvironmentVariableIntValue("SEVENTHSLIDE_TEST_SHUTDOWN_SECONDS", &set);
    if (set && seconds == 0) {
        return;
    }
    // Never freed: the watchdog reads it while static objects are destroyed.
    auto* watch = new Watch;
    watch->seconds = set && seconds > 0 ? std::min(seconds, k_longest_seconds) : k_default_seconds;
    watch->tests_result = tests_result;
    if (argc > 0 && argv[0] != nullptr) {
        // The program's own name, without its folder.
        const char* name = argv[0];
        for (const char* p = argv[0]; *p != '\0'; ++p) {
            if (*p == '/' || *p == '\\') {
                name = p + 1;
            }
        }
        watch->program.add(name);
    }
    // What it was asked to run: ctest names one test.
    for (int i = 1; i < argc; ++i) {
        watch->program.add(" \"");
        watch->program.add(argv[i]);
        watch->program.add('"');
    }
    g_watch = watch;

#ifdef _WIN32
    // Never closed: the thread may set it at any time.
    HANDLE started = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (HANDLE thread = CreateThread(nullptr, 64 * 1024, watch_thread, started,
                                     STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr)) {
        CloseHandle(thread);
        // Started before the program's teardown: a thread's start takes the
        // loader lock.
        if (started != nullptr) {
            WaitForSingleObject(started, 5'000);
        }
    }
#else
    try {
        std::thread([] {
            std::this_thread::sleep_for(std::chrono::seconds(g_watch->seconds));
            fire();
        }).detach();
    } catch (...) {
        // No thread to spare: the program ends unwatched, as before.
    }
#endif
}

void enter_shutdown_step(ShutdownStep step)
{
    g_step.store(static_cast<int>(step));
}

void end_before_dll_teardown([[maybe_unused]] int result)
{
#ifdef _WIN32
    g_result.store(result);
    g_ending.store(true);
#endif
}

}  // namespace seventhslide::test
