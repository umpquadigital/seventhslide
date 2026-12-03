#pragma once

// What every interface of this program, the operator's and a signage
// machine's, sets up once its QGuiApplication is made.
//
// Seam: the app layer.

#include <QFont>

namespace seventhslide::app {

/// Set up the numeric locale and the video player's libraries, the font and
/// the controls' style. The font.
QFont set_up_interface();

}  // namespace seventhslide::app
