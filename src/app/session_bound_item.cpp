#include "session_bound_item.hpp"

#include "session_facade.hpp"

namespace seventhslide::app {

SessionBoundItem::SessionBoundItem(QQuickItem* parent)
    : QQuickItem(parent)
{
}

SessionFacade* SessionBoundItem::session() const
{
    return link_.get();
}

void SessionBoundItem::setSession(SessionFacade* session)
{
    if (!link_.reset(session)) {
        return;
    }
    if (session != nullptr) {
        // A session destroyed first is let go of as if set to none.
        keep(connect(session, &QObject::destroyed, this, [this] { setSession(nullptr); }));
        connect_session(*session);
    }
    emit sessionChanged();
    session_changed();
}

SessionBoundPaintedItem::SessionBoundPaintedItem(QQuickItem* parent)
    : QQuickPaintedItem(parent)
{
}

SessionFacade* SessionBoundPaintedItem::session() const
{
    return link_.get();
}

void SessionBoundPaintedItem::setSession(SessionFacade* session)
{
    if (!link_.reset(session)) {
        return;
    }
    if (session != nullptr) {
        // A session destroyed first is let go of as if set to none.
        keep(connect(session, &QObject::destroyed, this, [this] { setSession(nullptr); }));
        connect_session(*session);
    }
    emit sessionChanged();
    update();
}

} // namespace seventhslide::app
