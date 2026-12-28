#include "canvas_interact.hpp"

#include "object_geometry_qml.hpp"
#include "qml_ids.hpp"

#include <seventhslide/canvas/interact.hpp>
#include <seventhslide/canvas/layout.hpp>

#include <QStringList>

#include <string>
#include <vector>

namespace seventhslide::app {
namespace {

[[nodiscard]] QVariantMap map_from_rect(const canvas::Rect& r)
{
    QVariantMap m;
    m.insert(QStringLiteral("id"), QString::fromStdString(r.id));
    m.insert(QStringLiteral("x"), r.x);
    m.insert(QStringLiteral("y"), r.y);
    m.insert(QStringLiteral("width"), r.w);
    m.insert(QStringLiteral("height"), r.h);
    m.insert(QStringLiteral("rotation"), r.rotation);
    m.insert(QStringLiteral("locked"), r.locked);
    m.insert(QStringLiteral("flip_h"), r.flip_h);
    m.insert(QStringLiteral("flip_v"), r.flip_v);
    return m;
}

[[nodiscard]] QVariantList list_from_rects(const std::vector<canvas::Rect>& rects)
{
    QVariantList out;
    out.reserve(static_cast<int>(rects.size()));
    for (const auto& r : rects) {
        out.push_back(map_from_rect(r));
    }
    return out;
}

} // namespace

QString CanvasInteract::hitHandle(qreal stageX, qreal stageY, const QVariantMap& rect,
                                  qreal scale) const
{
    const auto handle = canvas::hit_handle(stageX, stageY, rect_from_map(rect), scale);
    return QString::fromUtf8(canvas::to_string(handle));
}

QString CanvasInteract::hitObject(qreal canvasX, qreal canvasY) const
{
    const auto objects = rects_from_list(objects_);
    const auto* hit = canvas::hit_object(canvasX, canvasY, objects);
    return hit ? QString::fromStdString(hit->id) : QString();
}

bool CanvasInteract::pointInRect(qreal canvasX, qreal canvasY, const QVariantMap& rect) const
{
    return canvas::point_in_rect(canvasX, canvasY, rect_from_map(rect));
}

QStringList CanvasInteract::hitMarquee(qreal x, qreal y, qreal w, qreal h) const
{
    return to_qt_list(canvas::hit_marquee(canvas::Rect{"", x, y, w, h}, rects_from_list(objects_)));
}

QVariantMap CanvasInteract::unionBounds(const QVariantList& rects) const
{
    return map_from_rect(canvas::union_bounds(rects_from_list(rects)));
}

QVariantMap CanvasInteract::dragged(const QString& mode, const QVariantList& start, qreal dx,
                                    qreal dy, bool snap) const
{
    const auto handle = canvas::from_string<canvas::Handle>(mode.toStdString());
    const geom::CanvasSize canvas{canvas_w_, canvas_h_};
    const auto from = rects_from_list(start);
    std::vector<std::string> ids;
    for (const auto& r : from) {
        ids.push_back(r.id);
    }
    const auto targets = canvas::snap_axis_targets(canvas, rects_from_list(objects_), ids);
    const auto snapped = canvas::snap_many(canvas::geometry_from_drag_many(handle, from, dx, dy, canvas),
                                           handle, targets, canvas, snap);
    QVariantMap m;
    m.insert(QStringLiteral("rects"), list_from_rects(snapped.rects));
    m.insert(QStringLiteral("vGuide"), snapped.v_guide);
    m.insert(QStringLiteral("hGuide"), snapped.h_guide);
    return m;
}

int CanvasInteract::cursorFor(const QString& handle, qreal rotation) const
{
    const auto held = canvas::turned_handle(canvas::from_string<canvas::Handle>(handle.toStdString()),
                                            rotation);
    switch (held) {
    case canvas::Handle::N:
    case canvas::Handle::S:
        return static_cast<int>(Qt::SizeVerCursor);
    case canvas::Handle::E:
    case canvas::Handle::W:
        return static_cast<int>(Qt::SizeHorCursor);
    case canvas::Handle::NE:
    case canvas::Handle::SW:
        return static_cast<int>(Qt::SizeBDiagCursor);
    case canvas::Handle::NW:
    case canvas::Handle::SE:
        return static_cast<int>(Qt::SizeFDiagCursor);
    case canvas::Handle::Move:
    case canvas::Handle::Pending:
        return static_cast<int>(Qt::SizeAllCursor);
    case canvas::Handle::None:
        break;
    }
    return static_cast<int>(Qt::ArrowCursor);
}

} // namespace seventhslide::app
