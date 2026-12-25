#include "live_thumb_item.hpp"

#include "live_library_controller.hpp"
#include "session_facade.hpp"

#include <QImage>

namespace seventhslide::app {

LiveThumbItem::LiveThumbItem(QQuickItem* parent)
    : QQuickItem(parent)
{
    setFlag(ItemHasContents, true);
}

SessionFacade* LiveThumbItem::session() const
{
    return link_.get();
}

void LiveThumbItem::setSession(SessionFacade* session)
{
    if (!link_.reset(session)) {
        return;
    }
    if (session != nullptr) {
        // A session destroyed first is let go of as if set to none.
        link_.keep(connect(session, &QObject::destroyed, this, [this] { setSession(nullptr); }));
        link_.keep(connect(session->liveLibrary(), &LiveLibraryController::thumbnailsChanged, this,
                           &LiveThumbItem::take_frame));
    }
    emit sessionChanged();
    take_frame();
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
