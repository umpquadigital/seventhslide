#pragma once

// The items that paint from the library context: the editor stage's shapes,
// pictures and text, with its fonts and image cache. Each takes the session
// as a typed ``session`` property, and draws again when it changes and when a
// library file arrives in it. What draws a show is ShowBoundItem's
// (show_bound_item.hpp).

#include "bound_link.hpp"

#include <QtQml/qqmlregistration.h>
#include <QQuickPaintedItem>

// The property's type is only named here; moc needs it whole to register it.
Q_MOC_INCLUDE("session_facade.hpp")

namespace seventhslide::app {

class SessionFacade;

/// QML: ``session: root.session`` on an item painted with QPainter.
class SessionBoundPaintedItem : public QQuickPaintedItem {
    Q_OBJECT
    QML_ANONYMOUS
    /// The session whose fonts and image cache it paints with; null paints
    /// nothing that needs them.
    Q_PROPERTY(seventhslide::app::SessionFacade* session READ session WRITE setSession NOTIFY sessionChanged)

public:
    using QQuickPaintedItem::QQuickPaintedItem;

    [[nodiscard]] SessionFacade* session() const;
    void setSession(SessionFacade* session);

signals:
    void sessionChanged();

private:
    BoundLink<SessionFacade> link_;
};

} // namespace seventhslide::app
