#pragma once

// QML: OverlayTextItem - markup laid out and painted the way an output paints
// a text box (layout::lay_out_overlay, render::paint_overlay_box), chords
// included. The slide editor's stage draws a slide's text box with it while
// the box is not being edited: QML's rich text has no way to put chords over
// words. The session's fonts and measurer lay it out and paint it.

#include "session_bound_item.hpp"

#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

namespace seventhslide::app {

class OverlayTextItem : public SessionBoundPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    /// The box, as the editor's object list has it (CanvasObjectModel): its
    /// words as inline markup, ``[chord]`` markers and all, its type in design
    /// px, its chords, and its effects and paragraph.
    Q_PROPERTY(QVariantMap object MEMBER object_ NOTIFY textChanged)
    /// Item px per design px: the box is laid out at design size and drawn
    /// scaled, so it wraps exactly as the output does.
    Q_PROPERTY(qreal designScale MEMBER design_scale_ NOTIFY textChanged)
    /// Item px the box is inset inside this item: room for the words' shadow,
    /// which a painted item clips at its own bounds.
    Q_PROPERTY(qreal padding MEMBER padding_ NOTIFY textChanged)

public:
    explicit OverlayTextItem(QQuickItem* parent = nullptr);

    void paint(QPainter* painter) override;

signals:
    void textChanged();

private:
    QVariantMap object_;
    qreal design_scale_ = 1.0;
    qreal padding_ = 0.0;
};

}  // namespace seventhslide::app
