// X11: a desktop output window keeps its shape through the window manager's
// aspect hint (WM_NORMAL_HINTS' PAspect), which the window manager applies as
// the operator drags an edge.

#include "output_window_shape.hpp"

#include <QGuiApplication>
#include <QWindow>
#include <QtGui/qguiapplication_platform.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>

namespace seventhslide::render {

void hold_window_aspect(QWindow& window, QSize aspect)
{
    // Not under xcb (Wayland, or offscreen as the tests run), or before the
    // window exists: there is no X window to hint.
    if (QGuiApplication::platformName() != QLatin1String("xcb") || window.handle() == nullptr) {
        return;
    }
    auto* app = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    // Null where Qt's xcb runs without Xlib.
    Display* display = app != nullptr ? app->display() : nullptr;
    if (display == nullptr) {
        return;
    }
    // Qt's own hints (its minimum size, position and gravity) are kept: only
    // the aspect is added or taken away.
    XSizeHints hints{};
    long supplied = 0;
    const auto xid = static_cast<::Window>(window.winId());
    if (XGetWMNormalHints(display, xid, &hints, &supplied) == 0) {
        hints = XSizeHints{};
    }
    if (aspect.isEmpty()) {
        hints.flags &= ~PAspect;
    } else {
        hints.flags |= PAspect;
        hints.min_aspect.x = hints.max_aspect.x = aspect.width();
        hints.min_aspect.y = hints.max_aspect.y = aspect.height();
    }
    XSetWMNormalHints(display, xid, &hints);
    XFlush(display);
}

}  // namespace seventhslide::render
