#pragma once

// QML facade over canvas::interact. One instance per stage; QML is chrome.

#include <seventhslide/geom/canvas.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

namespace seventhslide::app {

class CanvasInteract : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(int canvasWidth READ canvasWidth WRITE setCanvasWidth NOTIFY canvasChanged)
    Q_PROPERTY(int canvasHeight READ canvasHeight WRITE setCanvasHeight NOTIFY canvasChanged)
    /// Back-to-front ``{id,x,y,w,h,rotation}``.
    Q_PROPERTY(QVariantList objects MEMBER objects_ NOTIFY objectsChanged)
public:
    explicit CanvasInteract(QObject* parent = nullptr);

    [[nodiscard]] int canvasWidth() const noexcept { return canvas_w_; }
    void setCanvasWidth(int w);
    [[nodiscard]] int canvasHeight() const noexcept { return canvas_h_; }
    void setCanvasHeight(int h);

    Q_INVOKABLE [[nodiscard]] QString hitHandle(qreal stageX, qreal stageY, const QVariantMap& rect,
                                                qreal scale) const;
    Q_INVOKABLE [[nodiscard]] QString hitObject(qreal canvasX, qreal canvasY) const;
    Q_INVOKABLE [[nodiscard]] bool pointInRect(qreal canvasX, qreal canvasY,
                                               const QVariantMap& rect) const;
    Q_INVOKABLE [[nodiscard]] QStringList hitMarquee(qreal x, qreal y, qreal w, qreal h) const;
    Q_INVOKABLE [[nodiscard]] QVariantMap unionBounds(const QVariantList& rects) const;
    Q_INVOKABLE [[nodiscard]] QVariantList geometryFromDragMany(const QString& mode,
                                                                const QVariantList& start, qreal dx,
                                                                qreal dy) const;
    Q_INVOKABLE [[nodiscard]] QVariantMap snapGeometryMany(const QVariantList& rects,
                                                           const QString& mode,
                                                           const QStringList& excludeIds,
                                                           bool enabled) const;
    Q_INVOKABLE [[nodiscard]] int cursorFor(const QString& handle) const;

signals:
    void canvasChanged();
    void objectsChanged();

private:
    int canvas_w_ = geom::k_reference_canvas.width;
    int canvas_h_ = geom::k_reference_canvas.height;
    QVariantList objects_;
};

} // namespace seventhslide::app
