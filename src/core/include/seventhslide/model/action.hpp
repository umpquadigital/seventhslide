#pragma once

// A rundown row's actions: what else happens as it is played. Each plays
// another row of the same service (a divider: the section under it), clears a
// stack, or starts, pauses or resets a timer.

#include "seventhslide/model/content.hpp"
#include "seventhslide/util/enum_names.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <variant>
#include <vector>

namespace seventhslide::model {

struct PlayAction {
    std::int64_t item_id = 0;

    [[nodiscard]] bool operator==(const PlayAction&) const = default;
};

struct ClearAction {
    std::string stack_id;

    [[nodiscard]] bool operator==(const ClearAction&) const = default;
};

enum class TimerWork : std::uint8_t { Start, Pause, Reset };

/// What an action that works a timer is called where one is stored.
inline constexpr util::Named<TimerWork> k_timer_works[] = {
    {TimerWork::Start, "start_timer"},
    {TimerWork::Pause, "pause_timer"},
    {TimerWork::Reset, "reset_timer"},
};

struct TimerAction {
    TimerWork work = TimerWork::Start;
    /// ``Timer::uid``: the same on every computer, and kept by a rename.
    std::string timer_uid;

    [[nodiscard]] bool operator==(const TimerAction&) const = default;
};

using Action = std::variant<PlayAction, ClearAction, TimerAction>;

/// The most actions a row has. They all run at once as it goes live, and a
/// list from a file or another computer can be any length.
inline constexpr std::size_t k_max_actions = 100;

/// ``item``'s actions, in the order they run: the first ``k_max_actions``.
/// Anything else in its list is passed over.
[[nodiscard]] std::vector<Action> actions_of(const ServiceItem& item);

/// ``item`` keeping ``actions``, in ``data["actions"]``: ``{"play": 12}``,
/// ``{"clear": "main"}`` and ``{"start_timer": "<uid>"}`` (``k_timer_works``).
/// With none it keeps no list.
void set_actions(ServiceItem& item, const std::vector<Action>& actions);

/// Have ``edit`` change each of ``item``'s actions, or drop it by returning
/// false. True when anything changed.
bool edit_actions(ServiceItem& item, const std::function<bool(Action&)>& edit);

}  // namespace seventhslide::model
