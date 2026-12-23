#pragma once

// A program that runs until it is told to stop (the server, a signage
// machine) ends the way the system asks a program to: its event loop
// returns, and everything it holds is put away, rather than the process
// simply being cut off.
//
// Seam: Qt Core; POSIX signals, or the Windows console and message queue.

namespace seventhslide::platform {

/// From now on, QCoreApplication::quit on:
///   - SIGTERM, SIGINT and SIGHUP (a service stopping, Ctrl+C, the terminal
///     closing). One already ignored stays so: started with nohup, the
///     program outlives the terminal that started it.
///   - Windows: the console's Ctrl+C, Ctrl+Break and closing, and WM_CLOSE
///     posted to the main thread itself (to no window), which is how
///     QProcess::terminate() asks a program with no window to stop. WM_CLOSE
///     to one of its windows still closes only that window. A console that
///     closes gives the program about five seconds to end.
/// Call once, on the main thread, once the QCoreApplication exists.
void quit_on_signals();

}  // namespace seventhslide::platform
