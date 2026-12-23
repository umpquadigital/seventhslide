#pragma once

// QML: FreeformShapeItem - the editor canvas' shape renderer.
//
// Paints through the same core geometry (geom/shape_path) and the same Qt painter
// (render/shape_painter) as audience output and thumbnails, so what the operator
// drags is what the congregation sees. A text box's frame (its fill and line)
// is the same item with the rectangle kind.

#include "session_bound_item.hpp"

#include <QtQml/qqmlregistration.h>
#include <QColor>
#include <QString>
#include <QVariant>
#include <QVariantMap>

namespace seventhslide::app {

class FreeformShapeItem : public SessionBoundPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString kind MEMBER kind_ NOTIFY shapeChanged)
    Q_PROPERTY(QString fill MEMBER fill_ NOTIFY shapeChanged)
    /// The fill's kind by its stored name (``solid``, ``none``, ...): none
    /// paints no fill whatever the colour.
    Q_PROPERTY(QString fillKind MEMBER fill_kind_ NOTIFY shapeChanged)
    /// A picture fill's file (``fill_picture_file``) and fit.
    Q_PROPERTY(QString fillPictureFile MEMBER fill_picture_file_ NOTIFY shapeChanged)
    Q_PROPERTY(QString fillPictureFit MEMBER fill_picture_fit_ NOTIFY shapeChanged)
    Q_PROPERTY(QString stroke MEMBER stroke_ NOTIFY shapeChanged)
    /// The line's dash by its stored name (``solid``, ``dash``, ``dot``,
    /// ``dash_dot``).
    Q_PROPERTY(QString dash MEMBER dash_ NOTIFY shapeChanged)
    /// The effects round the shape, as the selection map carries them
    /// (``effects``: canvas::Effects' stored form). Their sizes are design
    /// px, scaled with the border.
    Q_PROPERTY(QVariantMap effects MEMBER effects_ NOTIFY shapeChanged)
    /// Border width in *design* px; multiplied by ``scaleFactor`` when painting.
    Q_PROPERTY(qreal strokeWidth MEMBER stroke_width_ NOTIFY shapeChanged)
    /// Stage zoom (canvas px -> item px). Only the border needs it; the outline
    /// itself is built from normalized adjustments and is scale-free.
    Q_PROPERTY(qreal scaleFactor MEMBER scale_factor_ NOTIFY shapeChanged)
    Q_PROPERTY(qreal corner MEMBER corner_ NOTIFY shapeChanged)
    Q_PROPERTY(int points MEMBER points_ NOTIFY shapeChanged)
    Q_PROPERTY(qreal inner MEMBER inner_ NOTIFY shapeChanged)
    Q_PROPERTY(qreal head MEMBER head_ NOTIFY shapeChanged)
    Q_PROPERTY(qreal thickness MEMBER thickness_ NOTIFY shapeChanged)
    /// A gradient fill: linear | radial, its angle, and its end colours.
    Q_PROPERTY(QString gradientKind MEMBER gradient_kind_ NOTIFY shapeChanged)
    Q_PROPERTY(qreal gradientAngle MEMBER gradient_angle_ NOTIFY shapeChanged)
    Q_PROPERTY(qreal gradientCenterX MEMBER gradient_center_x_ NOTIFY shapeChanged)
    Q_PROPERTY(qreal gradientCenterY MEMBER gradient_center_y_ NOTIFY shapeChanged)
    Q_PROPERTY(QString gradientFrom MEMBER gradient_from_ NOTIFY shapeChanged)
    Q_PROPERTY(QString gradientTo MEMBER gradient_to_ NOTIFY shapeChanged)
    /// A drawn shape's points, each [x, y, smooth] as shares of the box.
    Q_PROPERTY(QVariantList path MEMBER path_ NOTIFY shapeChanged)
    Q_PROPERTY(bool closed MEMBER closed_ NOTIFY shapeChanged)
    /// An open outline's ends: none | arrow | dot.
    Q_PROPERTY(QString lineStart MEMBER line_start_ NOTIFY shapeChanged)
    Q_PROPERTY(QString lineEnd MEMBER line_end_ NOTIFY shapeChanged)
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
    QString kind_ = QStringLiteral("rectangle");
    QString fill_picture_file_;
    QString fill_picture_fit_ = QStringLiteral("cover");
    QString fill_;
    QString fill_kind_ = QStringLiteral("solid");
    QString stroke_;
    QString dash_ = QStringLiteral("solid");
    QVariantMap effects_;
    qreal stroke_width_ = 2.0;
    qreal scale_factor_ = 1.0;
    qreal corner_ = 0.18;
    int points_ = 5;
    qreal inner_ = 0.38;
    qreal head_ = 0.35;
    qreal thickness_ = 0.45;
    QString gradient_kind_;
    qreal gradient_angle_ = 90;
    qreal gradient_center_x_ = 0.5;
    qreal gradient_center_y_ = 0.5;
    QString gradient_from_;
    QString gradient_to_;
    QVariantList path_;
    bool closed_ = false;
    QString line_start_;
    QString line_end_;
    qreal padding_ = 0.0;
};

} // namespace seventhslide::app
