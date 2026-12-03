#pragma once

// A schedule's times, which are wall-clock times in its program's time zone,
// as the instants planning works on (signage/plan.hpp), and as people read
// them.
//
// A time that falls in a daylight-saving gap is the first instant after the
// gap; a time that occurs twice is its first occurrence. So the repeated hour
// at the end of daylight saving never moves anything backwards.
//
// Seam: Qt Core (QTimeZone). Call on any thread.

#include <seventhslide/signage/plan.hpp>

#include <QString>
#include <QTimeZone>

#include <optional>
#include <string_view>

namespace seventhslide::app {

/// The instant local time ``local`` (``yyyy-MM-ddTHH:mm:ss``) is in
/// ``zone``; none for an empty time (Now, Forever) or one that is no time. A
/// zone that is not valid reads it as UTC.
[[nodiscard]] std::optional<signage::Instant> instant_in(const QTimeZone& zone,
                                                         std::string_view local);

/// ``local`` as people read it: "Mon 30 Nov 2026, 09:00"; empty for none.
[[nodiscard]] QString local_time_text(std::string_view local);

}  // namespace seventhslide::app
