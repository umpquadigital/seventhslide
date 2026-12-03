#include "live_frame_item.hpp"

#include <utility>

namespace seventhslide::app {

LiveFrameItem::LiveFrameItem(QQuickItem* parent)
    : ShowBoundItem(parent)
{
    setFlag(ItemHasContents, true);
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
