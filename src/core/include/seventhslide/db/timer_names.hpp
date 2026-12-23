#pragma once

// A timer's name, as what shows the timer finds it by
// (canvas/clock_timer.hpp): which are the same, and which clocks look for one.
// Seam: Qt Core, and Qt SQL via Database.

#include "seventhslide/canvas/clock_timer.hpp"
#include "seventhslide/db/database.hpp"
#include "seventhslide/model/timer.hpp"

#include <QString>

#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::db {

/// ``name`` as it is looked for: two names with the same key are one timer's.
/// Case and the spaces round it are aside. Empty for no name.
[[nodiscard]] QString timer_name_key(std::string_view name);

/// The first name two of ``timers``, all of one level, have between them;
/// "" when each has its own.
[[nodiscard]] std::string shared_timer_name(const std::vector<model::Timer>& timers);

/// What has a clock that looks for a timer called ``name``, by name and each
/// once: outputs (in their themes), style profiles, slides, and the services
/// and signage programs that hold a copy of one. ``follows`` is ``Service``
/// or ``Library``.
[[nodiscard]] std::vector<std::string> clocks_looking_for(Database& db, canvas::ClockFollows follows,
                                                          std::string_view name);

}  // namespace seventhslide::db
