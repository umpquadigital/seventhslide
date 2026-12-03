#pragma once

// The items that draw from the library context: the editor stage's painted
// shapes, pictures and text (its fonts and image cache) and the Live tab's
// thumbnails. Each takes the session as a typed ``session`` property,
// follows what it needs of it while it holds it, and draws again when it
// changes. What draws a show is ShowBoundItem's (show_bound_item.hpp).
//
// An item painted with QPainter is a QQuickPaintedItem and the rest are
// QQuickItems, and moc takes no template, so there are two bases. What they
// do is BoundLink's.

#include "bound_link.hpp"

#include <QtQml/qqmlregistration.h>
#include <QQuickItem>
#include <QQuickPaintedItem>

#include <utility>

// The property's type is only named here; moc needs it whole to register it.
Q_MOC_INCLUDE("session_facade.hpp")

namespace seventhslide::app {

class SessionFacade;

/// QML: ``session: root.session`` on an item drawn as a scene graph node.
class SessionBoundItem : public QQuickItem {
    Q_OBJECT
    QML_ANONYMOUS
    /// The session it draws from; null draws nothing.
    Q_PROPERTY(seventhslide::app::SessionFacade* session READ session WRITE setSession NOTIFY sessionChanged)

public:
    explicit SessionBoundItem(QQuickItem* parent = nullptr);

    [[nodiscard]] SessionFacade* session() const;
    void setSession(SessionFacade* session);

signals:
    void sessionChanged();

protected:
    /// Connect what the item follows of the session just taken, each
    /// connection kept with keep().
    virtual void connect_session(SessionFacade& /*session*/) {}
    /// Draw again from the session now held (or none).
    virtual void session_changed() = 0;
    void keep(QMetaObject::Connection connection) { link_.keep(std::move(connection)); }

private:
    BoundLink<SessionFacade> link_;
};

/// QML: ``session: root.session`` on an item painted with QPainter.
class SessionBoundPaintedItem : public QQuickPaintedItem {
    Q_OBJECT
    QML_ANONYMOUS
    /// The session whose fonts and image cache it paints with; null paints
    /// nothing that needs them.
    Q_PROPERTY(seventhslide::app::SessionFacade* session READ session WRITE setSession NOTIFY sessionChanged)

public:
    explicit SessionBoundPaintedItem(QQuickItem* parent = nullptr);

    [[nodiscard]] SessionFacade* session() const;
    void setSession(SessionFacade* session);

signals:
    void sessionChanged();

protected:
    /// Connect what the item follows of the session just taken, each
    /// connection kept with keep().
    virtual void connect_session(SessionFacade& /*session*/) {}
    void keep(QMetaObject::Connection connection) { link_.keep(std::move(connection)); }

private:
    BoundLink<SessionFacade> link_;
};

} // namespace seventhslide::app
