#pragma once

// A test program that does not end once its tests have: a watchdog fails it.
//
// Catch2 returns, then test_main.cpp closes the Qt application and returns
// from main(), and the program's teardown runs. On Windows CI, test
// programs have printed that their tests passed and then not been done
// until ctest stopped them minutes later. Armed once the tests are done,
// the watchdog ends a program still running after the limit with a nonzero
// exit code, so the test fails, and says on stderr which program and test it
// was, which step of the ending it was in and, on Windows x64, every
// thread's stack.
//
// SEVENTHSLIDE_TEST_SHUTDOWN_SECONDS sets the limit (60 by default); 0 turns
// the watchdog off, to leave a hung program for a debugger.
//
// On Windows, what runs after ExitProcess (each DLL's teardown) is out of its
// reach: ExitProcess ends every other thread first, the watchdog's included.
// A test program has been stuck there, so it does not go there: once its own
// static objects are destroyed and its exit handlers have run,
// ``end_before_dll_teardown`` ends it. A program that ended but left one it
// started holding its output, which ctest reads to its end, still runs into
// ctest's timeout, with no message.

namespace seventhslide::test {

/// Where the program's ending is, for the watchdog's message.
enum class ShutdownStep {
    /// Deleting the Qt application: it waits for Qt's thread pools, and for
    /// the threads that make mpv cores and try streams' encoders.
    ClosingApplication,
    /// Returning from main(): static objects' destructors and exit handlers.
    Exiting,
};

/// Starts the watchdog. ``tests_result`` is what Catch2 returned: the
/// message says whether the tests passed. The program is ``ClosingApplication``
/// until told otherwise.
void arm_shutdown_watchdog(int argc, const char* const* argv, int tests_result);

/// The program has reached ``step``.
void enter_shutdown_step(ShutdownStep step);

/// On Windows, ends the program with ``result`` as the last of its exit
/// handlers, so no DLL's teardown runs. Elsewhere, nothing.
void end_before_dll_teardown(int result);

}  // namespace seventhslide::test
