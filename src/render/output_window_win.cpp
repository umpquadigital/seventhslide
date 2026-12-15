// Windows: a desktop output window keeps its shape by changing the rectangle
// WM_SIZING proposes while the operator drags an edge or a corner.

#include "output_window_shape.hpp"

#include <windows.h>

#include <cmath>

namespace seventhslide::render {

bool keep_aspect_while_sizing(void* message, QSize aspect)
{
    const auto* msg = static_cast<const MSG*>(message);
    if (msg->message != WM_SIZING || aspect.isEmpty()) {
        return false;
    }
    // The proposed rectangle is the whole window's: its title bar and
    // borders take no part in the shape.
    RECT outer{};
    RECT client{};
    if (GetWindowRect(msg->hwnd, &outer) == 0 || GetClientRect(msg->hwnd, &client) == 0) {
        return false;
    }
    const LONG frame_w = (outer.right - outer.left) - (client.right - client.left);
    const LONG frame_h = (outer.bottom - outer.top) - (client.bottom - client.top);
    const double ratio = static_cast<double>(aspect.width()) / aspect.height();
    auto* r = reinterpret_cast<RECT*>(msg->lParam);
    const LONG w = (r->right - r->left) - frame_w;
    const LONG h = (r->bottom - r->top) - frame_h;
    switch (msg->wParam) {
    case WMSZ_TOP:
    case WMSZ_BOTTOM:
        // The height is dragged: the width follows, from the left.
        r->right = r->left + std::lround(h * ratio) + frame_w;
        break;
    case WMSZ_TOPLEFT:
    case WMSZ_TOPRIGHT:
        // A top corner: the width leads, and the top edge follows it.
        r->top = r->bottom - std::lround(w / ratio) - frame_h;
        break;
    default:
        // The left or right edge, or a bottom corner: the width leads.
        r->bottom = r->top + std::lround(w / ratio) + frame_h;
        break;
    }
    return true;
}

}  // namespace seventhslide::render
