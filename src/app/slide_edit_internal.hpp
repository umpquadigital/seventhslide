#pragma once

// What the slide editor's sub-sessions' files share (slide_edit_session.cpp
// and the slide_*_session.cpp beside it). Private to src/app.

#include <seventhslide/model/transition.hpp>

#include <QString>

#include <algorithm>

namespace seventhslide::app {

/// The type's name; a transition of no length is a cut.
[[nodiscard]] inline QString transition_type_label(const model::Transition& spec)
{
    return spec.plays() ? QString::fromUtf8(model::to_string(spec.type)) : QStringLiteral("cut");
}

/// ``type`` and ``duration_ms`` from QML as a transition.
[[nodiscard]] inline model::Transition spec_from_qml(const QString& type,
                                                     int duration_ms,
                                                     const QString& direction = {})
{
    model::Transition spec;
    spec.type = model::transition_type_from_string(type.toStdString());
    spec.duration_ms = std::max(0, duration_ms);
    spec.direction = model::transition_direction_from_string(direction.toStdString());
    return spec;
}

}  // namespace seventhslide::app
