#pragma once

// What the application's end waits for besides Qt's thread pools: work on
// threads the program never joins, such as the one that makes mpv cores, so
// that none is inside a library while the program's static objects and
// libraries are torn down. One Qt post routine, run as QCoreApplication goes
// (inside main()), waits for each in turn, five seconds at most for all of
// them; a wait that runs out says so in the log. Work started after it has
// run is not waited for.
// Seam: Qt Core.

#include <chrono>
#include <functional>

namespace seventhslide::render {

/// Have the application's end wait for some work: ``finish`` waits for it at
/// most the time it is given, and returns true once it is done. When it is
/// not, the log says "SeventhSlide: <what> as the program ended" (``what``
/// is a string literal). Any thread, once for each kind of work, while the
/// application lives.
void wait_at_application_end(const char* what,
                             std::function<bool(std::chrono::milliseconds)> finish);

}  // namespace seventhslide::render
