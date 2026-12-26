#pragma once

// What every interface of this program, the operator's and a signage
// machine's, sets up once its QGuiApplication is made.

#include <QFont>

namespace seventhslide::app {

/// Set up the numeric locale, the font and the controls' style. The font.
QFont set_up_interface();

}  // namespace seventhslide::app
