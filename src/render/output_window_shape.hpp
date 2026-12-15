#pragma once

// The shape a desktop output window keeps while the operator resizes it
// (OutputWindow::set_keep_aspect), each windowing system's own way. Wayland
// has none: there the window is only fitted to the shape when it changes.
// Private to src/render.

#include <QSize>
#include <QtGlobal>

class QWindow;

namespace seventhslide::render {

/// Hold ``window``'s contents in ``aspect``'s shape as it is resized; an
/// empty ``aspect`` lets go. X11: the window manager's aspect hint
/// (output_window_x11.cpp). macOS: the NSWindow's content aspect ratio
/// (output_window_mac.mm). Elsewhere nothing: Windows keeps it in
/// ``keep_aspect_while_sizing``. Qt states the window's size hints anew when
/// it is shown or resizes it, which drops this: call it again after those.
void hold_window_aspect(QWindow& window, QSize aspect);

#if defined(Q_OS_WIN)
/// Windows: when ``message`` (a MSG) is WM_SIZING, change the rectangle it
/// carries so the window's client area has ``aspect``'s shape, following the
/// edge being dragged. Whether it was one (output_window_win.cpp).
bool keep_aspect_while_sizing(void* message, QSize aspect);
#endif

}  // namespace seventhslide::render
