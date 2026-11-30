// The tests' application as the app has it: its own font and style, not the
// system's, and its QML engine collecting garbage as the app's does
// (test_qt_app.hpp).

#include "qml_memory.hpp"
#include "test_qt_app.hpp"
#include "ui_font.hpp"

namespace seventhslide::test {

void use_app_look()
{
    app::collect_qml_garbage_whole();
    QGuiApplication::setFont(app::operator_ui_font());
    app::use_operator_ui_style();
}

}  // namespace seventhslide::test
