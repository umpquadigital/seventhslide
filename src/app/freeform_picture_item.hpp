#pragma once

// QML: FreeformPictureItem - the stage's picture, painted as the output
// paints a picture object (render/picture_painter): its crop, fit, recolour
// and transparency, with its effects round it. The picture is the library's
// file, decoded through the session's image cache.

#include "session_bound_item.hpp"

#include <QtQml/qqmlregistration.h>
#include <QString>
#include <QVariant>

namespace seventhslide::app {

class FreeformPictureItem : public SessionBoundPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    /// The library image file (``filename`` of a picture object).
    Q_PROPERTY(QString filename MEMBER filename_ NOTIFY pictureChanged)
    /// ``contain``, ``cover`` or ``fill``.
    Q_PROPERTY(QString fit MEMBER fit_ NOTIFY pictureChanged)
    /// The canvas::Object: its crop, recolor, tint, transparency and effects,
    /// whose sizes are design px, scaled by ``scaleFactor``.
    Q_PROPERTY(QVariant object READ object WRITE setObject NOTIFY pictureChanged)
    Q_PROPERTY(qreal scaleFactor MEMBER scale_factor_ NOTIFY pictureChanged)
    /// Item px the box is inset inside this item: room for the effects.
    Q_PROPERTY(qreal padding MEMBER padding_ NOTIFY pictureChanged)

public:
    explicit FreeformPictureItem(QQuickItem* parent = nullptr);

    [[nodiscard]] QVariant object() const { return object_; }
    void setObject(const QVariant& object);

    void paint(QPainter* painter) override;

signals:
    void pictureChanged();

private:
    QString filename_;
    QString fit_ = QStringLiteral("contain");
    QVariant object_;
    qreal scale_factor_ = 1.0;
    qreal padding_ = 0.0;
};

}  // namespace seventhslide::app
