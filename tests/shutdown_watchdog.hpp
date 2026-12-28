#pragma once

// A test program that does not end once its tests have: a watchdog fails it.
//
// On Windows CI, test programs have printed that their tests passed and then
// hung until ctest stopped them. The watchdog ends a program still running
// after the limit with a nonzero exit code, and says on stderr which
// program and test it was and which step of the ending it was in.
//
// SEVENTHSLIDE_TEST_SHUTDOWN_SECONDS sets the limit (60 by default); 0 turns
// the watchdog off, to leave a hung program for a debugger.
//
// On Windows, ExitProcess ends every other thread, the watchdog's included,
// before each DLL's teardown runs, and a test program has been stuck there:
// ``end_before_dll_teardown`` ends it before that. If a program it started
// still holds its output, which ctest reads to its end, the test runs into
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

void enter_shutdown_step(ShutdownStep step);

/// On Windows, ends the program with ``result`` as the last of its exit
/// handlers, so no DLL's teardown runs. Elsewhere, nothing.
void end_before_dll_teardown(int result);

}  // namespace seventhslide::test
