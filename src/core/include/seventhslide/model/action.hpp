#pragma once

// A rundown row's actions: what else happens as it is played. Each plays
// another row of the same service (a divider: the section under it), clears a
// stack, works a timer, blanks or freezes what outputs show, or sends the stage
// message.
//
// A divider's run as its section starts: its header is used, it is played, or an
// item in it goes live after another section's (Session::section).

#include "seventhslide/model/content.hpp"
#include "seventhslide/util/enum_names.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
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

enum class Display : std::uint8_t { Blank, Freeze };

/// What an action that blanks or freezes is called where one is stored.
inline constexpr util::Named<Display> k_displays[] = {
    {Display::Blank, "blank"},
    {Display::Freeze, "freeze"},
};

/// Blanks or freezes, or lifts it.
struct DisplayAction {
    enum class Of : std::uint8_t {
        All,  ///< every output on that is not exempt
        Output,
        Stack,
    };

    Display what = Display::Blank;
    bool on = true;
    Of of = Of::All;
    /// The output's or the stack's; empty for all.
    std::string id;

    [[nodiscard]] bool operator==(const DisplayAction&) const = default;
};

/// Sends the stage message.
struct MessageAction {
    /// Empty takes down the one up.
    std::string text;

    [[nodiscard]] bool operator==(const MessageAction&) const = default;
};

/// The most characters a stage message has, as ``QString::size`` counts them.
inline constexpr int k_longest_message = 500;
/// Whether ``text`` is no longer than that, and one line as it is sent
/// (``QString::simplified``).
[[nodiscard]] bool message_fits(std::string_view text);

struct Action : std::variant<PlayAction, ClearAction, TimerAction, DisplayAction, MessageAction> {
    using variant::variant;

    /// A divider's: an item going live does not run it.
    bool header_only = false;

    [[nodiscard]] bool operator==(const Action&) const = default;
};

/// The most actions a row has. They all run at once as it goes live, and a
/// list from a file or another computer can be any length.
inline constexpr std::size_t k_max_actions = 100;

/// ``item``'s actions, in the order they run: the first ``k_max_actions``.
/// Anything else in its list is passed over.
[[nodiscard]] std::vector<Action> actions_of(const ServiceItem& item);

/// ``item`` keeping ``actions``, in ``data["actions"]``: ``{"play": 12}``,
/// ``{"clear": "main"}``, ``{"start_timer": "<uid>"}`` (``k_timer_works``),
/// ``{"message": "text"}``, and ``{"blank": true}`` (``k_displays``; false lifts
/// it) with ``"output"`` or ``"stack"`` for one alone. Each has
/// ``"header_only": true`` too when it is. With none it keeps no list.
void set_actions(ServiceItem& item, const std::vector<Action>& actions);

/// Have ``edit`` change each of ``item``'s actions, or drop it by returning
/// false. True when anything changed.
bool edit_actions(ServiceItem& item, const std::function<bool(Action&)>& edit);

}  // namespace seventhslide::model
