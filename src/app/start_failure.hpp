#pragma once

// What stopped the operator window from opening, told to the person. A
// window program on Windows has no console, so it is a message box there;
// elsewhere stderr has it already, and this shows nothing. main() calls it
// for an ordinary start, never for --startup-check (startup_check.hpp),
// whose box no one would close.

#include <QStringList>

namespace seventhslide::app {

/// ``errors``: what the QML engine said while the window loaded.
void show_start_failure(const QStringList& errors);

}  // namespace seventhslide::app
