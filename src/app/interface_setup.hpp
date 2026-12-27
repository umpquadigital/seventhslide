#pragma once

// What every interface of this program, the operator's and a signage
// machine's, sets up once its QGuiApplication is made.

#include <QFont>

namespace seventhslide::app {

/// Set up the English plurals, the program's names, the numeric locale, the
/// controls' style and the font, which it returns.
QFont set_up_interface();

}  // namespace seventhslide::app
