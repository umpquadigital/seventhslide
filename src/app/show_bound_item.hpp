#pragma once

// The items that draw a show: the live pictures in the Controller's wells and
// the output cards' previews. Each takes the show's console as a typed
// ``show`` property, follows what it needs of it while it holds it, and
// draws again when it changes. The show's counterpart of
// SessionBoundPaintedItem.

#include "bound_link.hpp"

#include <QtQml/qqmlregistration.h>
#include <QQuickItem>

#include <utility>

// The property's type is only named here; moc needs it whole to register it.
Q_MOC_INCLUDE("show_console.hpp")

namespace seventhslide::app {

class ShowConsole;

/// QML: ``show: root.show`` on an item drawn as a scene graph node.
class ShowBoundItem : public QQuickItem {
    Q_OBJECT
    QML_ANONYMOUS
    /// The show it draws; null draws nothing.
    Q_PROPERTY(seventhslide::app::ShowConsole* show READ show WRITE setShow NOTIFY showChanged)

public:
    explicit ShowBoundItem(QQuickItem* parent = nullptr);

    [[nodiscard]] ShowConsole* show() const;
    void setShow(ShowConsole* show);

signals:
    void showChanged();

protected:
    /// Connect what the item follows of the show just taken, each connection
    /// kept with keep().
    virtual void connect_show(ShowConsole& /*show*/) {}
    /// Draw again from the show now held (or none).
    virtual void show_changed() = 0;
    void keep(QMetaObject::Connection connection) { link_.keep(std::move(connection)); }

private:
    BoundLink<ShowConsole> link_;
};

}  // namespace seventhslide::app
