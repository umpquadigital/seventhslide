#include "live_frame_item.hpp"

#include <utility>

namespace seventhslide::app {

LiveFrameItem::LiveFrameItem(QQuickItem* parent)
    : ShowBoundItem(parent)
{
    setFlag(ItemHasContents, true);
}

void LiveFrameItem::setView(SideView* view)
{
    if (view_ == view) {
        return;
    }
    if (view_) {
        disconnect(view_, nullptr, this, nullptr);
    }
    view_ = view;
    if (view_) {
        // Another picture on the side, or another stack in focus.
        connect(view_, &SideView::focusedStackChanged, this, &LiveFrameItem::take_frame);
    }
    emit viewChanged();
    take_frame();
}

void LiveFrameItem::show_frame(QImage frame)
{
    if (!picture_.take(std::move(frame))) {
        return;
    }
    setImplicitSize(picture_.image().width(), picture_.image().height());
    update();
}

QSGNode* LiveFrameItem::updatePaintNode(QSGNode* old, UpdatePaintNodeData* /*data*/)
{
    return picture_.paint(*this, old);
}

} // namespace seventhslide::app
