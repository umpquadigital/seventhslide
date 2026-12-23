#pragma once

// QML: FreeformPictureItem - the stage's picture, painted as the output
// paints a picture object (render/picture_painter): its crop, fit, recolour
// and transparency, with its effects round it. The picture is the library's
// file, decoded through the session's image cache.

#include "session_bound_item.hpp"

#include <QtQml/qqmlregistration.h>
#include <QString>
#include <QVariantMap>

namespace seventhslide::app {

class FreeformPictureItem : public SessionBoundPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    /// The library image file (``filename`` of a picture object).
    Q_PROPERTY(QString filename MEMBER filename_ NOTIFY pictureChanged)
    /// ``contain``, ``cover`` or ``fill``.
    Q_PROPERTY(QString fit MEMBER fit_ NOTIFY pictureChanged)
    /// canvas::Picture's stored form (crop, recolor, tint, transparency).
    Q_PROPERTY(QVariantMap picture MEMBER picture_ NOTIFY pictureChanged)
    /// canvas::Effects' stored form; sizes in design px, scaled by ``scaleFactor``.
    Q_PROPERTY(QVariantMap effects MEMBER effects_ NOTIFY pictureChanged)
    Q_PROPERTY(qreal scaleFactor MEMBER scale_factor_ NOTIFY pictureChanged)
    /// Item px the box is inset inside this item: room for the effects.
    Q_PROPERTY(qreal padding MEMBER padding_ NOTIFY pictureChanged)

public:
    explicit FreeformPictureItem(QQuickItem* parent = nullptr);

    void paint(QPainter* painter) override;

signals:
    void pictureChanged();

protected:
    /// The session's image cache decodes the file; it is painted again when
    /// a library file arrives, as its picture may be it.
    void connect_session(SessionFacade& session) override;

private:
    QString filename_;
    QString fit_ = QStringLiteral("contain");
    QVariantMap picture_;
    QVariantMap effects_;
    qreal scale_factor_ = 1.0;
    qreal padding_ = 0.0;
};

}  // namespace seventhslide::app
