#include "session_bound_item.hpp"

#include "media_controller.hpp"
#include "session_facade.hpp"

namespace seventhslide::app {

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
        link_.keep(connect(session, &QObject::destroyed, this, [this] { setSession(nullptr); }));
        link_.keep(connect(session->media(), &MediaController::filesArrived, this, [this] { update(); }));
    }
    emit sessionChanged();
    update();
}

} // namespace seventhslide::app
