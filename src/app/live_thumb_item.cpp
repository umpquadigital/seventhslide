#include "live_thumb_item.hpp"

#include "live_library_controller.hpp"
#include "session_facade.hpp"

#include <QImage>

namespace seventhslide::app {

LiveThumbItem::LiveThumbItem(QQuickItem* parent)
    : SessionBoundItem(parent)
{
    setFlag(ItemHasContents, true);
}

void LiveThumbItem::connect_session(SessionFacade& session)
{
    keep(connect(session.liveLibrary(), &LiveLibraryController::thumbnailsChanged, this,
                 &LiveThumbItem::take_frame));
}

void LiveThumbItem::setSourceKey(const QString& key)
{
    if (key_ == key) {
        return;
    }
    key_ = key;
    emit sourceKeyChanged();
    take_frame();
}

void LiveThumbItem::take_frame()
{
    SessionFacade* facade = session();
    if (!picture_.take(facade != nullptr ? facade->liveLibrary()->thumbnail(key_) : QImage())) {
        return;
    }
    setImplicitSize(picture_.image().width(), picture_.image().height());
    update();
}

QSGNode* LiveThumbItem::updatePaintNode(QSGNode* old, UpdatePaintNodeData* /*data*/)
{
    return picture_.paint(*this, old);
}

} // namespace seventhslide::app
