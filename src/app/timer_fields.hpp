#pragma once

// A timer's settings as QML edits them: ``{uid, name, kind, lengthS, limitS,
// timeOfDayS}``, ``kind`` as it is stored (model/timer.hpp) and the times in
// seconds. ``uid`` is "" for one not made yet.

#include <seventhslide/model/timer.hpp>

#include <QString>
#include <QVariantMap>

namespace seventhslide::app {

[[nodiscard]] QVariantMap timer_to_fields(const model::Timer& timer);
/// In range (``model::normalized``); what is left out is as ``timer`` has it.
[[nodiscard]] model::Timer timer_from_fields(const QVariantMap& fields, model::Timer timer = {});

/// Why two timers of one level may not both be called ``name``.
[[nodiscard]] QString timer_name_taken(const QString& name);

}  // namespace seventhslide::app
