#pragma once

// A library a test makes takes no copy of the shipped fonts: copying them
// into each would be much of the app's tests' time (qt_app_look.cpp). A test
// about the copy, or one that needs the shipped fonts in its library, takes it
// while a ``TakingShippedFonts`` lives. Made after the tests' application,
// which turns the copy off as it starts (``QtBootstrap``,
// ``ensure_qt_application``), and before the library opens, as the copy is
// asked for as it opens. ``took_shipped_fonts`` waits for the copy.

#include "font_controller.hpp"
#include "test_wait.hpp"

#include <seventhslide/db/font_repository.hpp>

namespace seventhslide::test {

class TakingShippedFonts {
public:
    TakingShippedFonts() : before_(app::FontController::set_takes_shipped_for_tests(true)) {}
    ~TakingShippedFonts() { (void)app::FontController::set_takes_shipped_for_tests(before_); }
    TakingShippedFonts(const TakingShippedFonts&) = delete;
    TakingShippedFonts& operator=(const TakingShippedFonts&) = delete;

private:
    bool before_;
};

/// Whether the library ``db`` holds took its copy of the shipped fonts within
/// ``wait_until``'s usual time. The copy is made on a worker as the library
/// opens; once it has come, the library's fonts are loaded again, at once
/// when nothing is live, and nothing drawn after that is missing them.
[[nodiscard]] inline bool took_shipped_fonts(db::Database& db)
{
    return wait_until([&db] { return db::FontRepository(db).bundled_taken(); });
}

}  // namespace seventhslide::test
