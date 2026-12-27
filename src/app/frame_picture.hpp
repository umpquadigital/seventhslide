#pragma once

// A picture that changes many times a second, drawn stretched to its item:
// each new picture goes to the GPU once, into the same texture while it keeps
// its size. LiveFrameItem's and LiveThumbItem's.
//
// ``paint`` is called on the render thread, the rest on the GUI thread.

#include <QImage>

class QQuickItem;
class QSGNode;

namespace seventhslide::app {

class FramePicture {
public:
    /// Hold ``frame``; false when it is the picture held already.
    bool take(QImage frame);
    [[nodiscard]] const QImage& image() const noexcept { return frame_; }
    /// ``item``'s node for the picture held, from ``old``; null for none.
    [[nodiscard]] QSGNode* paint(QQuickItem& item, QSGNode* old);

private:
    QImage frame_;
    /// The node does not show ``frame_`` yet.
    bool upload_ = false;
};

}  // namespace seventhslide::app
