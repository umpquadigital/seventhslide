// The tests' application as the app has it: its own font and style, not the
// system's, its counts in English (plurals.hpp), and its QML engine
// collecting garbage as the app's does (test_qt_app.hpp); and work marked
// never to run on the window's thread
// failing the test that runs it there (off_gui.hpp). A library a test makes
// takes no copy of the shipped fonts, unless the test asks for one
// (shipped_fonts.hpp).

#include "font_controller.hpp"
#include "off_gui.hpp"
#include "plurals.hpp"
#include "qml_memory.hpp"
#include "test_qt_app.hpp"
#include "ui_font.hpp"

#include <catch2/catch_test_macros.hpp>

namespace seventhslide::test {

void fail_work_marked_off_gui()
{
    // Marked work runs on the window's thread only when it is the test's.
    app::set_off_gui_violation_handler(
        [](const char* what) { FAIL_CHECK(what << " ran on the window's thread"); });
}

void use_app_look()
{
    fail_work_marked_off_gui();
    (void)app::FontController::set_takes_shipped_for_tests(false);
    app::collect_qml_garbage_whole();
    QGuiApplication::setFont(app::operator_ui_font());
    app::use_operator_ui_style();
    // As long as the application, which the tests never delete.
    static const app::EnglishPlurals plurals;
}

}  // namespace seventhslide::test
