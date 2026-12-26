#pragma once

// QML: FreeformShapeItem - the editor canvas' shape renderer.
//
// Paints through the same core geometry (geom/shape_path) and the same Qt painter
// (render/shape_painter) as audience output and thumbnails, so what the operator
// drags is what the congregation sees. Any object but a shape is painted as a
// rectangle: a text box's frame, its fill and line.

#include "session_bound_item.hpp"

#include <QtQml/qqmlregistration.h>
#include <QVariantMap>

namespace seventhslide::app {

class FreeformShapeItem : public SessionBoundPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    /// The object, as the editor's object list has it (CanvasObjectModel): its
    /// outline, fill, line and effects, whose sizes are design px.
    Q_PROPERTY(QVariantMap object MEMBER object_ NOTIFY shapeChanged)
    /// Stage zoom (canvas px -> item px): the line and the effects are painted
    /// at it. The outline is built from shares of the box and is scale-free.
    Q_PROPERTY(qreal scaleFactor MEMBER scale_factor_ NOTIFY shapeChanged)
    /// Item-px inset of the shape box inside this item. QQuickPaintedItem clips to
    /// its own bounds, and a centred border spills half its width past the box -
    /// lay the item out with negative margins of ``padding`` to keep that visible.
    Q_PROPERTY(qreal padding MEMBER padding_ NOTIFY shapeChanged)

public:
    explicit FreeformShapeItem(QQuickItem* parent = nullptr);

    void paint(QPainter* painter) override;

signals:
    void shapeChanged();

protected:
    /// The session's image cache decodes a picture fill's file; it is painted
    /// again when a library file arrives, as its picture may be it.
    void connect_session(SessionFacade& session) override;

private:
    QVariantMap object_;
    qreal scale_factor_ = 1.0;
    qreal padding_ = 0.0;
};

} // namespace seventhslide::app
