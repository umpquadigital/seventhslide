#pragma once

// Object geometry as both canvas editors' QML hands it over: a pointer over
// the stage, a drag, a resize of several objects at once.

#include <seventhslide/canvas/layout.hpp>

#include <QVariantList>
#include <QVariantMap>

#include <vector>

namespace seventhslide::app {

/// ``{id, x, y, w, h, rotation, locked, flipH, flipV}``, or the names of a
/// canvas object: ``width``, ``height``, ``flip_h``, ``flip_v``.
[[nodiscard]] inline canvas::Rect rect_from_map(const QVariantMap& m)
{
    canvas::Rect r;
    r.id = m.value(QStringLiteral("id")).toString().toStdString();
    r.x = m.value(QStringLiteral("x")).toDouble();
    r.y = m.value(QStringLiteral("y")).toDouble();
    r.w = m.value(QStringLiteral("w"), m.value(QStringLiteral("width"))).toDouble();
    r.h = m.value(QStringLiteral("h"), m.value(QStringLiteral("height"))).toDouble();
    r.rotation = m.value(QStringLiteral("rotation")).toDouble();
    r.locked = m.value(QStringLiteral("locked")).toBool();
    r.flip_h = m.value(QStringLiteral("flipH"), m.value(QStringLiteral("flip_h"))).toBool();
    r.flip_v = m.value(QStringLiteral("flipV"), m.value(QStringLiteral("flip_v"))).toBool();
    return r;
}

[[nodiscard]] inline std::vector<canvas::Rect> rects_from_list(const QVariantList& list)
{
    std::vector<canvas::Rect> out;
    out.reserve(static_cast<std::size_t>(list.size()));
    for (const auto& row : list) {
        out.push_back(rect_from_map(row.toMap()));
    }
    return out;
}

}  // namespace seventhslide::app
