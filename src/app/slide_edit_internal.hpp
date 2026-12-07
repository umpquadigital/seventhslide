#pragma once

// What the slide editor's sub-sessions' files share (slide_edit_session.cpp
// and the slide_*_session.cpp beside it). Private to src/app.

#include <seventhslide/canvas/object.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/model/transition.hpp>

#include <QString>

#include <algorithm>
#include <optional>

namespace seventhslide::app {

/// The type's name; a transition of no length is a cut.
[[nodiscard]] inline QString transition_type_label(const model::Transition& spec)
{
    return spec.plays() ? QString::fromUtf8(model::to_string(spec.type)) : QStringLiteral("cut");
}

/// ``type`` and ``duration_ms`` from QML as a transition; nullopt for
/// ``inherit`` (a slide background following the theme).
[[nodiscard]] inline std::optional<model::Transition> spec_from_qml(const QString& type,
                                                                  int duration_ms,
                                                                  const QString& direction = {})
{
    if (type == QLatin1String("inherit")) {
        return std::nullopt;
    }
    model::Transition spec;
    spec.type = model::transition_type_from_string(type.toStdString());
    spec.duration_ms = std::max(0, duration_ms);
    spec.direction = model::transition_direction_from_string(direction.toStdString());
    return spec;
}

[[nodiscard]] inline QString plain_of(const canvas::Object& o)
{
    const auto lines = model::parse_editor_lines(o.text, o.bold, o.italic, o.underline);
    return QString::fromStdString(model::plain_text_lines(lines));
}

}  // namespace seventhslide::app
