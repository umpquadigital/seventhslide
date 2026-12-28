#pragma once

// QML facade over canvas::interact. One instance per stage; QML is chrome.

#include <seventhslide/geom/canvas.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

namespace seventhslide::app {

class CanvasInteract : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(int canvasWidth MEMBER canvas_w_)
    Q_PROPERTY(int canvasHeight MEMBER canvas_h_)
    /// Back-to-front, as the session gives them: ``{id,x,y,width,height,rotation}``.
    Q_PROPERTY(QVariantList objects MEMBER objects_)
public:
    Q_INVOKABLE [[nodiscard]] QString hitHandle(qreal stageX, qreal stageY, const QVariantMap& rect,
                                                qreal scale) const;
    Q_INVOKABLE [[nodiscard]] QString hitObject(qreal canvasX, qreal canvasY) const;
    Q_INVOKABLE [[nodiscard]] bool pointInRect(qreal canvasX, qreal canvasY,
                                               const QVariantMap& rect) const;
    Q_INVOKABLE [[nodiscard]] QStringList hitMarquee(qreal x, qreal y, qreal w, qreal h) const;
    Q_INVOKABLE [[nodiscard]] QVariantMap unionBounds(const QVariantList& rects) const;
    Q_INVOKABLE [[nodiscard]] QVariantMap dragged(const QString& mode, const QVariantList& start,
                                                  qreal dx, qreal dy, bool snap) const;
    /// Where the turn handle of ``rect`` goes, in stage pixels: ``{x, y}``, its
    /// stem from ``{fromX, fromY}``.
    Q_INVOKABLE [[nodiscard]] QVariantMap turnHandle(const QVariantMap& rect, qreal scale) const;
    /// ``start`` as the turn handle leaves it, dragged between two canvas
    /// points: ``{rects, angle}``. ``steps`` holds the turn to steps; else
    /// ``snap`` takes it to a level or slanting angle it is near.
    Q_INVOKABLE [[nodiscard]] QVariantMap turned(const QVariantList& start, const QPointF& from,
                                                 const QPointF& to, bool steps, bool snap) const;
    /// The cursor for ``handle`` of a box turned ``rotation`` degrees.
    Q_INVOKABLE [[nodiscard]] int cursorFor(const QString& handle, qreal rotation) const;

private:
    int canvas_w_ = geom::k_reference_canvas.width;
    int canvas_h_ = geom::k_reference_canvas.height;
    QVariantList objects_;
};

} // namespace seventhslide::app
